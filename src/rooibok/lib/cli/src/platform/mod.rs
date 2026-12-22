// Copyright 2022 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use anyhow::{anyhow, Result};
use async_trait::async_trait;
use blocking::Unblock;
use fidl_fuchsia_virtualization::{GuestManagerProxy, GuestMarker, GuestProxy, LinuxManagerProxy};
use fuchsia_async as fasync;
use futures::future::Either;
use futures::io::{AsyncReadExt, AsyncWriteExt};
use guest_cli_args::GuestType;
use std::io::{Read, Write};
use std::os::fd::{AsFd, AsRawFd, BorrowedFd, FromRawFd, IntoRawFd, RawFd};

#[cfg(target_os = "fuchsia")]
mod fuchsia;
#[cfg(target_os = "fuchsia")]
pub use fuchsia::*;

#[cfg(not(target_os = "fuchsia"))]
mod host;
#[cfg(not(target_os = "fuchsia"))]
pub use host::*;

// NOTE: This logic is partially duplicated in //src/rooibok/bin/guest/src/services.rs,
// but that will be removed once this migration to a common codebase is finished.
// TODO(https://fxbug.dev/42067874): Remove other implementation.
pub enum Stdio {
    Stdin,
    Stdout,
    Stderr,
}

impl AsRawFd for Stdio {
    fn as_raw_fd(&self) -> RawFd {
        match self {
            Stdio::Stdin => std::io::stdin().as_raw_fd(),
            Stdio::Stdout => std::io::stdout().as_raw_fd(),
            Stdio::Stderr => std::io::stderr().as_raw_fd(),
        }
    }
}

pub struct UnbufferedStdio(Option<std::fs::File>);

impl UnbufferedStdio {
    // Unbuffer stdio by creating a File from the raw FD, but without taking ownership of the FD.
    // This allows for using interactive commands, and the custom Drop implementation prevents
    // the file from closing the stdio FD upon destruction.
    fn new(stdio: Stdio) -> Self {
        // A note about safety: Using from_raw_fd requires that the fd remains valid. As this is
        // only using the process stdio handles, validity can be assumed for the life of th
        // process.
        unsafe { Self { 0: Some(std::fs::File::from_raw_fd(stdio.as_raw_fd())) } }
    }
}

impl AsRawFd for UnbufferedStdio {
    fn as_raw_fd(&self) -> RawFd {
        self.0.as_ref().unwrap().as_raw_fd()
    }
}

impl AsFd for UnbufferedStdio {
    fn as_fd(&self) -> BorrowedFd<'_> {
        self.0.as_ref().unwrap().as_fd()
    }
}

impl Drop for UnbufferedStdio {
    fn drop(&mut self) {
        // Prevent the file from closing the fd (which it doesn't own).
        _ = self.0.take().unwrap().into_raw_fd();
    }
}

impl Write for UnbufferedStdio {
    fn write(&mut self, buf: &[u8]) -> Result<usize, std::io::Error> {
        self.0.as_mut().unwrap().write(buf)
    }

    fn flush(&mut self) -> Result<(), std::io::Error> {
        self.0.as_mut().unwrap().flush()
    }
}

impl Read for UnbufferedStdio {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize, std::io::Error> {
        self.0.as_mut().unwrap().read(buf)
    }
}

pub struct GuestConsole {
    input: Option<fasync::Socket>,
    output: Option<fasync::Socket>,
}

impl GuestConsole {
    pub fn new(input: fidl::Socket, output: fidl::Socket) -> Result<Self> {
        Ok(GuestConsole {
            input: Some(fasync::Socket::from_socket(input)),
            output: Some(fasync::Socket::from_socket(output)),
        })
    }

    pub fn get_unblocked_stdio(stdio: Stdio) -> Unblock<UnbufferedStdio> {
        Unblock::new(UnbufferedStdio::new(stdio))
    }

    pub async fn run<R: futures::io::AsyncRead + Unpin, W: futures::io::AsyncWrite + Unpin>(
        mut self,
        host_tx: R,
        mut host_rx: W,
    ) -> Result<()> {
        let mut input = self.input.take().expect("run can only be called once");
        let output = self.output.take().expect("run can only be called once");
        let mut host_tx = host_tx;

        // stdin -> guest. Ctrl+D (EOF, or a lone 0x04) detaches; not sent
        // to the guest. Guest -> stdout until that happens.
        let guest_input = async {
            let mut buf = [0u8; 1024];
            loop {
                let n = host_tx.read(&mut buf).await?;
                if n == 0 {
                    break;
                }
                if n == 1 && buf[0] == 0x04 {
                    break;
                }
                input.write_all(&buf[..n]).await?;
            }
            Ok::<(), anyhow::Error>(())
        };
        let guest_output = futures::io::copy(output, &mut host_rx);

        let result = match futures::future::try_select(std::pin::pin!(guest_input), guest_output)
            .await
        {
            Ok(_) => Ok(()),
            Err(Either::Left((e, _))) => Err(e),
            Err(Either::Right((e, _))) => Err(e.into()),
        };
        let _ = std::io::Write::write_all(&mut std::io::stdout(), b"\n");
        let _ = std::io::Write::flush(&mut std::io::stdout());
        result
    }

    pub async fn run_with_stdio(self) -> Result<()> {
        // Ctrl+C must reach the guest as 0x03, not SIGINT on rbk. Raw PTY
        // (when stdin is a pty) plus SIG_IGN. Ctrl+D still detaches.
        let _raw = raw_stdin_guard();
        let _sigint = IgnoreSigint::enter();
        self.run(
            GuestConsole::get_unblocked_stdio(Stdio::Stdin),
            GuestConsole::get_unblocked_stdio(Stdio::Stdout),
        )
        .await
    }
}

struct IgnoreSigint {
    prev: libc::sighandler_t,
}

impl IgnoreSigint {
    fn enter() -> Self {
        unsafe {
            let prev = libc::signal(libc::SIGINT, libc::SIG_IGN);
            Self { prev: prev as libc::sighandler_t }
        }
    }
}

impl Drop for IgnoreSigint {
    fn drop(&mut self) {
        unsafe {
            libc::signal(libc::SIGINT, self.prev);
        }
    }
}

#[cfg(target_os = "fuchsia")]
fn raw_stdin_guard() -> Option<RawStdin> {
    RawStdin::new()
}

#[cfg(not(target_os = "fuchsia"))]
fn raw_stdin_guard() -> Option<()> {
    None
}

/// Host pty FEATURE_RAW so ISIG is off and 0x03 is readable as data.
#[cfg(target_os = "fuchsia")]
struct RawStdin {
    pty: fidl_fuchsia_hardware_pty::DeviceSynchronousProxy,
    previous_feature: u32,
}

#[cfg(target_os = "fuchsia")]
impl RawStdin {
    fn new() -> Option<Self> {
        if unsafe { libc::isatty(std::io::stdin().as_raw_fd()) } == 0 {
            return None;
        }
        let channel = fdio::clone_channel(&std::io::stdin()).ok()?;
        let pty = fidl_fuchsia_hardware_pty::DeviceSynchronousProxy::new(channel);
        let (status, previous_feature) =
            pty.clr_set_feature(0, 0, zx::MonotonicInstant::INFINITE).ok()?;
        if zx::Status::from_raw(status) != zx::Status::OK {
            return None;
        }
        let (status, _) = pty
            .clr_set_feature(
                0,
                fidl_fuchsia_hardware_pty::FEATURE_RAW,
                zx::MonotonicInstant::INFINITE,
            )
            .ok()?;
        if zx::Status::from_raw(status) != zx::Status::OK {
            return None;
        }
        Some(Self { pty, previous_feature })
    }
}

#[cfg(target_os = "fuchsia")]
impl Drop for RawStdin {
    fn drop(&mut self) {
        if (self.previous_feature & fidl_fuchsia_hardware_pty::FEATURE_RAW)
            != fidl_fuchsia_hardware_pty::FEATURE_RAW
        {
            let _ = self.pty.clr_set_feature(
                fidl_fuchsia_hardware_pty::FEATURE_RAW,
                0,
                zx::MonotonicInstant::INFINITE,
            );
        }
    }
}

#[async_trait(?Send)]
pub trait PlatformServices {
    async fn connect_to_linux_manager(&self) -> Result<LinuxManagerProxy>;

    async fn connect_to_manager(&self, guest_type: GuestType) -> Result<GuestManagerProxy>;

    async fn connect_to_guest(&self, guest_type: GuestType) -> Result<GuestProxy> {
        let guest_manager = self.connect_to_manager(guest_type).await?;
        let (guest, guest_server_end) = fidl::endpoints::create_proxy::<GuestMarker>();
        guest_manager.connect(guest_server_end).await?.map_err(|err| anyhow!("{:?}", err))?;
        Ok(guest)
    }
}

#[cfg(test)]
mod test {
    use super::*;
    use fidl::HandleBased;

    #[fasync::run_singlethreaded(test)]
    async fn guest_console_copies_async_stream() {
        // Wire up a mock guest console, mocking out the virtio-console on a guest.
        let (guest_console_socket, guest_console_tx) = fidl::Socket::create_stream();
        let guest_console_rx =
            guest_console_tx.duplicate_handle(fidl::Rights::SAME_RIGHTS).unwrap();
        let guest_console = GuestConsole::new(guest_console_rx, guest_console_tx)
            .expect("failed to make guest console");

        // This represents a host's stdio. While stdout and stdin are unidirectional, sockets
        // are bidirectional so we can duplicate one and split it into both in and out.
        let (host_stdio, host_stdin_sock) = fidl::Socket::create_stream();
        let host_stdout_sock = host_stdin_sock.duplicate_handle(fidl::Rights::SAME_RIGHTS).unwrap();
        let host_stdout = fasync::Socket::from_socket(host_stdout_sock);
        let host_stdin = fasync::Socket::from_socket(host_stdin_sock);

        // Have the "guest" write this command to its console stdout, which should be pushed to our
        // stdout.
        let test_string = "Test Command";
        guest_console_socket.write(format!("{test_string}").as_bytes()).unwrap();

        // Drop the endpoint, which looks like the guest terminating (and sends an EOF).
        drop(guest_console_socket);

        guest_console.run(host_stdin, host_stdout).await.expect("failed to complete!");

        let mut buffer = [0; 1024];
        let n = host_stdio.read(&mut buffer[..]).expect("failed to read from socket");

        assert_eq!(n, test_string.len());
        assert_eq!(String::from_utf8(buffer[..n].to_vec()).unwrap(), test_string);
    }
}
