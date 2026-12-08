//! The command line. No arguments: the window. With arguments the options below apply; `--headless` runs without a
//! window (terminal only).

use std::path::PathBuf;

use crate::protocol;

pub const HELP: &str = "\
用途：把 Kiro Crew 会话的状态通过 USB 串口发给 Ki-board 摸鱼（Off the Hook）（只读，不向 Kiro Crew 发消息、不批准、不改配置），并接收摸鱼上的“知道了”。

用法：aquarium-companion [选项]
  不带参数：打开 Companion 窗口（日志、设置、托盘）。

选项：
  --port <名称|auto>   串口名（如 COM5、/dev/cu.usbmodem1101、/dev/ttyUSB0）。默认 auto：对每个 USB 串口发一条 VER，选回答 ki-board-aquarium 的那个。
  --baud <n>           波特率，默认 115200（摸鱼 UART0）。
  --watch <会话键>     只关注这个会话，可重复（最多 6 个，按给出顺序固定在前几个槽位，其余槽位不用，本次运行有效）。不给就用设置里的槽位（默认 6 个全自动，不含 Bot 派出的 worker）。
  --headless           不开窗口，只在终端运行（日志打印到终端，Ctrl+C 退出）。
  --log-file <路径>    同时写滚动日志文件（512 KiB 一个，保留一个旧文件）。
  --no-board-raw       不记录板子的原始串口日志（#M、#KIROCODE 等）。
  -v / -vv             终端输出：默认只有 Crew 和程序消息；-v 加发送帧和板子返回帧；-vv 再加板子原始日志。
  --list-ports         列出 USB 串口后退出。
  --test-baud          高速传输自检：逐档（921600、460800、230400）试切波特率并输出每档结果，不装主题。会擦掉 --slot 指定槽位里的主题（和删除一样），所以必须同时给 --slot 和 --yes。先退出 Companion 窗口（它占着串口）。
  --slot <A|B>         --test-baud 用的主题槽位。
  --yes                确认 --test-baud 可以擦掉那个槽位。
  --list-sessions      列出 Kiro Crew 会话（序号、状态、截断标题）后退出（需要网关身份校验通过）。
  --version            显示版本。
  -h, -help, --help, -?  显示本用法。

带 --port / --watch / --no-board-raw / --log-file / -v 但没有 --headless 时，窗口照常打开，这些选项只对本次运行生效，不改已保存的设置。

先决条件：摸鱼菜单里打开“Kiro Crew 互动”（默认关）；Kiro Crew 在这台电脑上运行。
日志里不会出现 .local_secret、令牌或 Cookie，发给板子的会话标题最多 48 字节（固件 0.3.4 及以上），不记录会话正文。
示例：
  aquarium-companion
  aquarium-companion --headless --port COM5 -v --log-file aquarium.log
";

#[derive(Debug, Default, PartialEq, Eq)]
pub struct Opts {
    pub port: Option<String>,
    pub baud: Option<u32>,
    pub watch: Vec<String>,
    pub log_file: Option<PathBuf>,
    /// `--no-board-raw` was given.
    pub no_board_raw: bool,
    pub verbose: u8,
    pub list_ports: bool,
    pub list_sessions: bool,
    /// `--test-baud`, with `--slot A|B` (1 or 2) and `--yes`.
    pub test_baud: bool,
    pub slot: Option<u8>,
    pub yes: bool,
    pub headless: bool,
    /// Started with at least one argument (the window then also echoes to the terminal).
    pub has_args: bool,
}

#[derive(Debug, PartialEq, Eq)]
pub enum Parsed {
    Help,
    Version,
    Run(Opts),
}

/// `args` are the arguments after the program name.
pub fn parse<I: IntoIterator<Item = String>>(args: I) -> Result<Parsed, String> {
    let mut a = args.into_iter();
    let mut o = Opts::default();
    while let Some(x) = a.next() {
        o.has_args = true;
        let mut val = |name: &str| a.next().ok_or(format!("{name} 需要一个值"));
        match x.as_str() {
            "-h" | "-help" | "--help" | "-?" => return Ok(Parsed::Help),
            "--version" => return Ok(Parsed::Version),
            "--port" => {
                let v = val("--port")?;
                o.port = (v != "auto").then_some(v);
            }
            "--baud" => o.baud = Some(val("--baud")?.parse().map_err(|_| "--baud 要一个整数".to_string())?),
            "--watch" => {
                let k = val("--watch")?;
                if o.watch.len() >= protocol::SLOTS {
                    return Err(format!("--watch 最多 {} 个", protocol::SLOTS));
                }
                o.watch.push(k);
            }
            "--headless" => o.headless = true,
            "--log-file" => o.log_file = Some(PathBuf::from(val("--log-file")?)),
            "--no-board-raw" => o.no_board_raw = true,
            "-v" => o.verbose = o.verbose.max(1),
            "-vv" => o.verbose = 2,
            "--list-ports" => o.list_ports = true,
            "--list-sessions" => o.list_sessions = true,
            "--test-baud" => o.test_baud = true,
            "--yes" => o.yes = true,
            "--slot" => {
                o.slot = Some(match val("--slot")?.to_ascii_uppercase().as_str() {
                    "A" | "1" => 1,
                    "B" | "2" => 2,
                    _ => return Err("--slot 要 A 或 B".into()),
                })
            }
            other => return Err(format!("不认识的参数 {other}，加 -h 看用法")),
        }
    }
    Ok(Parsed::Run(o))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn p(a: &[&str]) -> Result<Parsed, String> {
        parse(a.iter().map(|s| s.to_string()))
    }

    #[test]
    fn no_arguments_is_the_window_and_options_parse() {
        assert_eq!(p(&[]), Ok(Parsed::Run(Opts::default())));
        let Ok(Parsed::Run(o)) = p(&["--headless", "--port", "COM5", "--baud", "9600", "--watch", "a", "--watch", "b", "-v", "-vv", "--log-file", "x.log", "--no-board-raw"]) else { panic!() };
        assert!(o.headless && o.has_args && o.no_board_raw);
        assert_eq!((o.port.as_deref(), o.baud, o.verbose), (Some("COM5"), Some(9600), 2));
        assert_eq!(o.watch, ["a", "b"]);
        assert_eq!(o.log_file, Some(PathBuf::from("x.log")));
        let Ok(Parsed::Run(o)) = p(&["--port", "auto"]) else { panic!() };
        assert_eq!(o.port, None);
        assert!(matches!(p(&["--list-ports"]), Ok(Parsed::Run(o)) if o.list_ports));
        assert!(matches!(p(&["--list-sessions"]), Ok(Parsed::Run(o)) if o.list_sessions));
        let Ok(Parsed::Run(o)) = p(&["--test-baud", "--slot", "b", "--yes"]) else { panic!() };
        assert!(o.test_baud && o.yes && o.slot == Some(2));
        assert!(p(&["--slot", "C"]).is_err());
    }

    #[test]
    fn help_version_and_bad_input() {
        for h in ["-h", "-help", "--help", "-?"] {
            assert_eq!(p(&[h]), Ok(Parsed::Help));
        }
        assert_eq!(p(&["--version"]), Ok(Parsed::Version));
        assert!(p(&["--port"]).is_err() && p(&["--baud", "x"]).is_err() && p(&["--nope"]).is_err());
        assert!(p(&["--watch", "1", "--watch", "2", "--watch", "3", "--watch", "4", "--watch", "5", "--watch", "6", "--watch", "7"]).is_err());
    }
}
