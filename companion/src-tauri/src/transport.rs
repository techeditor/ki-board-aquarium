//! The transport between the Companion and the board: lines in, lines out. The first implementation is the USB serial
//! port (UART0, 115200 8N1, shared with the board's text commands and logs). A BLE GATT transport (write + notify
//! characteristics, one frame per write) implements the same trait later; the frames do not change.

use std::io::{self, Read, Write};
use std::time::{Duration, Instant};

pub trait Transport: Send {
    /// Next complete line (without the line end), or `None` after `timeout` without one.
    fn read_line(&mut self, timeout: Duration) -> io::Result<Option<String>>;
    fn write_line(&mut self, line: &str) -> io::Result<()>;
    /// Raw bytes (the binary data frames of a theme install).
    fn write_bytes(&mut self, _bytes: &[u8]) -> io::Result<()> {
        Err(io::Error::new(io::ErrorKind::Unsupported, "this transport cannot send raw bytes"))
    }
    /// Change the serial rate (theme install); a transport without a rate refuses.
    fn set_baud(&mut self, _baud: u32) -> io::Result<()> {
        Err(io::Error::new(io::ErrorKind::Unsupported, "this transport has no baud rate"))
    }
    /// For the log: `COM5 115200`.
    fn describe(&self) -> String;
}

/// Splits a byte stream into lines. Lines over `MAX` bytes are dropped (a log line cut by noise).
#[derive(Default)]
pub struct LineSplitter {
    buf: Vec<u8>,
    lines: std::collections::VecDeque<String>,
}

const MAX: usize = 1024;

impl LineSplitter {
    pub fn push(&mut self, bytes: &[u8]) {
        for &b in bytes {
            if b == b'\n' || b == b'\r' {
                if !self.buf.is_empty() {
                    self.lines.push_back(String::from_utf8_lossy(&self.buf).into_owned());
                    self.buf.clear();
                }
            } else if self.buf.len() < MAX {
                self.buf.push(b);
            } else {
                self.buf.clear();
            }
        }
    }

    pub fn pop(&mut self) -> Option<String> {
        self.lines.pop_front()
    }
}

/// A serial port opened with the `serialport` crate.
pub struct SerialTransport {
    port: Box<dyn serialport::SerialPort>,
    name: String,
    baud: u32,
    split: LineSplitter,
}

impl SerialTransport {
    pub fn open(name: &str, baud: u32) -> io::Result<Self> {
        let port = serialport::new(name, baud)
            .timeout(Duration::from_millis(50))
            .open()
            .map_err(|e| io::Error::new(io::ErrorKind::Other, e.description))?;
        Ok(Self { port, name: name.to_string(), baud, split: LineSplitter::default() })
    }
}

impl SerialTransport {
    /// Wait until the driver's output queue is empty, for at most `max` (polled, never a blocking call).
    fn drain(&mut self, max: Duration) {
        let end = Instant::now() + max;
        while Instant::now() < end && self.port.bytes_to_write().map_or(false, |n| n > 0) {
            std::thread::sleep(Duration::from_millis(2));
        }
    }
}

impl Transport for SerialTransport {
    fn read_line(&mut self, timeout: Duration) -> io::Result<Option<String>> {
        let end = Instant::now() + timeout;
        loop {
            if let Some(l) = self.split.pop() {
                return Ok(Some(l));
            }
            let mut b = [0u8; 256];
            match self.port.read(&mut b) {
                Ok(0) => {}
                Ok(n) => self.split.push(&b[..n]),
                Err(e) if matches!(e.kind(), io::ErrorKind::TimedOut | io::ErrorKind::WouldBlock) => {}
                Err(e) => return Err(e),
            }
            if self.split.lines.is_empty() && Instant::now() >= end {
                return Ok(None);
            }
        }
    }

    // No `flush()` here: on Windows it is FlushFileBuffers, which has no timeout and waits until the driver has sent every
    // byte. After a rate change it could block for good (Companion 0.4.6: the link thread stopped after a theme install,
    // the port stayed open, the board stayed "offline" even after its own restart, and closing the program could not
    // release COM5 until the USB cable was pulled). WriteFile already runs under the port's write timeout and hands the
    // bytes to the driver; `drain` waits for them with a deadline where that matters.
    fn write_line(&mut self, line: &str) -> io::Result<()> {
        self.port.write_all(line.as_bytes())
    }

    fn write_bytes(&mut self, bytes: &[u8]) -> io::Result<()> {
        self.port.write_all(bytes)
    }

    fn set_baud(&mut self, baud: u32) -> io::Result<()> {
        self.drain(Duration::from_millis(500));
        self.port.set_baud_rate(baud).map_err(|e| io::Error::new(io::ErrorKind::Other, e.description))?;
        self.baud = baud;
        self.split = LineSplitter::default(); // bytes read at the old rate are noise
        let _ = self.port.clear(serialport::ClearBuffer::Input); // never TXABORT: what is queued must still go out
        Ok(())
    }

    fn describe(&self) -> String {
        format!("{} {}", self.name, self.baud)
    }
}

/// USB serial ports (name, description), for `--list-ports` and the automatic search.
pub fn usb_ports() -> Vec<(String, String)> {
    serialport::available_ports()
        .unwrap_or_default()
        .into_iter()
        .filter_map(|p| match p.port_type {
            serialport::SerialPortType::UsbPort(u) => {
                Some((p.port_name, format!("USB {:04x}:{:04x} {}", u.vid, u.pid, u.product.unwrap_or_default())))
            }
            _ => None,
        })
        .collect()
}

/// Find the board: ask every USB serial port `VER` and take the one that answers `#VER,ki-board-aquarium,...`.
/// Only USB ports are asked, and only with this one harmless command. Err says why nothing was found, with the system's
/// error for every port that could not be opened (on Windows "Access is denied" means another program holds the port).
pub fn find_board(baud: u32) -> Result<String, String> {
    let ports = usb_ports();
    let mut busy = vec![];
    for (name, _) in &ports {
        let mut t = match SerialTransport::open(name, baud) {
            Ok(t) => t,
            Err(e) => {
                busy.push(format!("{name}: {e}"));
                continue;
            }
        };
        let _ = t.write_line("\nVER\n");
        let end = Instant::now() + Duration::from_millis(900);
        while Instant::now() < end {
            if let Ok(Some(l)) = t.read_line(Duration::from_millis(100)) {
                if l.starts_with("#VER,ki-board-aquarium") || l.starts_with("#HELLO,ki-board-aquarium") || l.starts_with("#BOOT,") && l.contains("ki-board-aquarium") {
                    return Ok(name.clone());
                }
            }
        }
    }
    Err(no_board_reason(ports.len(), &busy))
}

/// The text for "no board found": no USB serial port at all, or the ports that could not be opened and why.
pub fn no_board_reason(n_ports: usize, busy: &[String]) -> String {
    if n_ports == 0 {
        "no USB serial port (is the board plugged in?)".into()
    } else if busy.is_empty() {
        format!("no Ki-board Aquarium answered on the {n_ports} USB serial port(s)")
    } else {
        format!("no Ki-board Aquarium answered; could not open {} (another program, e.g. a Companion still running, may hold it)", busy.join(", "))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_no_board_text_names_the_ports_that_could_not_be_opened() {
        assert!(no_board_reason(0, &[]).contains("no USB serial port"));
        assert!(no_board_reason(2, &[]).contains("2 USB serial port"));
        let t = no_board_reason(1, &["COM5: Access is denied.".into()]);
        assert!(t.contains("COM5: Access is denied.") && t.contains("Companion still running"), "{t}");
    }

    #[test]
    fn splits_lines_over_chunks_and_drops_runaways() {
        let mut s = LineSplitter::default();
        s.push(b"#M,1,2");
        assert!(s.pop().is_none());
        s.push(b",3\r\n{\"v\":1}*00\n\n#X");
        assert_eq!(s.pop().as_deref(), Some("#M,1,2,3"));
        assert_eq!(s.pop().as_deref(), Some("{\"v\":1}*00"));
        assert!(s.pop().is_none());
        s.push(&vec![b'a'; 2000]);
        s.push(b"\nok\n");
        assert!(s.pop().is_some_and(|l| l.len() < MAX)); // the overlong run was cut, only its tail is left
        assert_eq!(s.pop().as_deref(), Some("ok"));
    }
}
