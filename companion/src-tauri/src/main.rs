//! `aquarium-companion`. Started without arguments (double click) it opens the window; with arguments it is the command
//! line program (see `cli.rs`). All of it lives in the library; this file only starts it.
//!
//! On Windows this is a GUI-subsystem program, so a double click shows no black console window. With arguments it
//! attaches to the console it was started from, so terminal output and `-v` / `-vv` work. (A PowerShell prompt does not
//! wait for a GUI-subsystem program: use `.\aquarium-companion.exe -h | Out-Host` to see output in order.)
#![cfg_attr(windows, windows_subsystem = "windows")]

#[cfg(windows)]
mod console {
    //! Give a GUI-subsystem process the console of the shell that started it (nothing happens on a double click).
    use std::os::windows::io::IntoRawHandle;
    extern "system" {
        fn AttachConsole(pid: u32) -> i32;
        fn GetStdHandle(n: u32) -> isize;
        fn SetStdHandle(n: u32, h: isize) -> i32;
    }
    pub fn attach() {
        unsafe {
            if AttachConsole(u32::MAX) == 0 {
                return; // no parent console: started from Explorer
            }
            for n in [-11i32 as u32, -12i32 as u32] {
                let h = GetStdHandle(n);
                if h == 0 || h == -1 {
                    // not redirected: point it at the console
                    if let Ok(f) = std::fs::OpenOptions::new().write(true).open("CONOUT$") {
                        SetStdHandle(n, f.into_raw_handle() as isize);
                    }
                }
            }
        }
    }
}

fn main() {
    #[cfg(windows)]
    if std::env::args().len() > 1 {
        console::attach();
    }
    std::process::exit(aquarium_companion::run());
}
