// Copyright 2022 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use argh::{ArgsInfo, FromArgValue, FromArgs};
use std::fmt;

#[derive(Copy, Clone, Debug, PartialEq, serde::Serialize, serde::Deserialize)]
pub enum GuestType {
    Debian,
    Termina,
    Zircon,
    Uos,
    Aibox,
}

impl FromArgValue for GuestType {
    fn from_arg_value(value: &str) -> Result<Self, String> {
        match value {
            "debian" => Ok(Self::Debian),
            "termina" => Ok(Self::Termina),
            "zircon" => Ok(Self::Zircon),
            "uos" => Ok(Self::Uos),
            "aibox" => Ok(Self::Aibox),
            _ => Err(format!(
                "Unrecognized guest type \"{}\". Supported guest types are: \
                \"debian\", \"termina\", \"zircon\", \"uos\", \"aibox\".",
                value
            )),
        }
    }
}

impl fmt::Display for GuestType {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match *self {
            GuestType::Debian => write!(f, "debian"),
            GuestType::Termina => write!(f, "termina"),
            GuestType::Zircon => write!(f, "zircon"),
            GuestType::Uos => write!(f, "uos"),
            GuestType::Aibox => write!(f, "aibox"),
        }
    }
}

impl GuestType {
    pub fn moniker(&self) -> &str {
        match self {
            GuestType::Debian => "/core/debian-guest-manager",
            GuestType::Termina => "/core/termina-guest-manager",
            GuestType::Zircon => "/core/zircon-guest-manager",
            GuestType::Uos | GuestType::Aibox => "/bootstrap/rooibok-vmm",
        }
    }

    pub fn guest_manager_interface(&self) -> &str {
        match *self {
            GuestType::Zircon => "fuchsia.virtualization.ZirconGuestManager",
            GuestType::Debian => "fuchsia.virtualization.DebianGuestManager",
            GuestType::Termina => "fuchsia.virtualization.TerminaGuestManager",
            GuestType::Uos => "fuchsia.virtualization.GuestManager.uos",
            GuestType::Aibox => "fuchsia.virtualization.GuestManager.aibox",
        }
    }

    pub fn gn_target_label(self) -> &'static str {
        match self {
            GuestType::Zircon => "//src/rooibok/bundles:zircon",
            GuestType::Debian => "//src/rooibok/bundles:debian",
            GuestType::Termina => "//src/rooibok/bundles:termina",
            GuestType::Uos => "//src/rooibok/bundles:uos",
            GuestType::Aibox => "//src/rooibok/bundles:aibox",
        }
    }

    pub fn gn_core_shard_label(&self) -> &'static str {
        match self {
            GuestType::Zircon => "//src/rooibok/bundles:zircon_core_shards",
            GuestType::Debian => "//src/rooibok/bundles:debian_core_shards",
            GuestType::Termina => "//src/rooibok/bundles:termina_core_shards",
            GuestType::Uos | GuestType::Aibox => "//src/rooibok/bundles:uos_core_shards",
        }
    }

    pub fn package_url(&self) -> &'static str {
        match self {
            GuestType::Zircon => "fuchsia-pkg://fuchsia.com/zircon_guest#meta/zircon_guest.cm",
            GuestType::Debian => "fuchsia-pkg://fuchsia.com/debian_guest#meta/debian_guest.cm",
            GuestType::Termina => "fuchsia-pkg://fuchsia.com/termina_guest#meta/termina_guest.cm",
            GuestType::Uos => "fuchsia-pkg://fuchsia.com/uos_guest#meta/uos_guest.cm",
            GuestType::Aibox => "fuchsia-pkg://fuchsia.com/aibox_guest#meta/aibox_guest.cm",
        }
    }

    pub fn all_guests() -> Vec<GuestType> {
        vec![GuestType::Uos, GuestType::Aibox]
    }
}

#[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
/// Top-level command.
pub struct GuestOptions {
    #[argh(subcommand)]
    pub nested: SubCommands,
}

#[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
#[argh(subcommand)]
pub enum SubCommands {
    Kick(crate::launch_args::LaunchArgs),
    Info(crate::list_args::ListArgs),
    Vcon(crate::attach_args::AttachArgs),
    Halt(crate::stop_args::StopArgs),
    Jolt(crate::jolt_args::JoltArgs),
}

pub mod mem_args {
    use super::*;
    /// Interact with the guest virtio-mem.
    #[derive(ArgsInfo, FromArgs, Debug, PartialEq)]
    #[argh(subcommand, name = "mem")]
    pub struct MemArgs {
        #[argh(subcommand)]
        pub mem_cmd: MemCommands,
    }
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand)]
    pub enum MemCommands {
        RequestPluggedMem(RequestPluggedMem),
        StatsMem(StatsMem),
    }

    /// Modify the requested amount of dynamically plugged memory.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "request-plugged")]
    pub struct RequestPluggedMem {
        #[argh(positional)]
        /// type of the guest
        pub guest_type: GuestType,
        #[argh(positional)]
        /// target amount of memory to be dynamically plugged
        pub size: u64,
    }
    /// See the stats of a guest's virtio-mem.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "stats")]
    pub struct StatsMem {
        #[argh(positional)]
        /// type of the guest
        pub guest_type: GuestType,
    }
}

pub mod balloon_args {
    use super::*;
    /// Interact with the guest memory balloon.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "balloon")]
    pub struct BalloonArgs {
        #[argh(subcommand)]
        pub balloon_cmd: BalloonCommands,
    }

    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand)]
    pub enum BalloonCommands {
        Set(BalloonSet),
        Stats(BalloonStats),
    }

    /// Modify the size of a memory balloon.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "set")]
    pub struct BalloonSet {
        #[argh(positional)]
        /// type of the guest
        pub guest_type: GuestType,
        #[argh(positional)]
        /// number of pages guest balloon will have after use.
        pub num_pages: u32,
    }

    /// See the stats of a guest's memory balloon.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "stats")]
    pub struct BalloonStats {
        #[argh(positional)]
        /// type of the guest
        pub guest_type: GuestType,
    }
}

pub mod socat_args {
    use super::*;
    /// Interact with the guest via socat.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "socat")]
    pub struct SocatArgs {
        #[argh(subcommand)]
        pub socat_cmd: SocatCommands,
    }

    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand)]
    pub enum SocatCommands {
        Listen(SocatListen),
        Connect(SocatConnect),
    }

    /// Create a socat connection on the specified port.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "connect")]
    pub struct SocatConnect {
        #[argh(positional)]
        /// type of the guest
        pub guest_type: GuestType,
        #[argh(positional)]
        /// guest port number to attempt to connect to
        pub guest_port: u32,
    }

    /// Listen through socat on the specified port.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "listen")]
    pub struct SocatListen {
        #[argh(positional)]
        /// type of the guest
        pub guest_type: GuestType,
        #[argh(positional)]
        /// host port number to accept incoming guest connections on
        pub host_port: u32,
    }
}

pub mod wipe_args {
    use super::*;
    /// Clears the stateful data for the target guest.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "wipe")]
    pub struct WipeArgs {
        #[argh(positional)]
        /// type of the guest
        pub guest_type: GuestType,
    }
}

pub mod vsockperf_args {
    use super::*;
    /// Perform a vsock micro benchmark on the target guest.
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    #[argh(subcommand, name = "vsock-perf")]
    pub struct VsockPerfArgs {
        #[argh(positional)]
        /// type of the guest
        pub guest_type: GuestType,
    }
}

pub mod list_args {
    use super::*;
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    /// Guest info. Usage: rbk info [uos|aibox]
    #[argh(subcommand, name = "info")]
    pub struct ListArgs {
        #[argh(positional)]
        /// optional guest type to get detailed information about
        pub guest_type: Option<GuestType>,
    }
}

pub mod launch_args {
    use super::*;
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    /// Kick a guest. Usage: rbk kick uos|aibox
    #[argh(subcommand, name = "kick")]
    pub struct LaunchArgs {
        #[argh(positional)]
        /// guest to kick: uos or aibox
        pub guest_type: GuestType,
        /// adds provided strings to the existing kernel command line
        #[argh(option)]
        pub cmdline_add: Vec<String>,
        /// enable a default net device
        #[argh(option)]
        pub default_net: Option<bool>,
        /// allocate 'bytes' of memory for the guest
        #[argh(option)]
        pub memory: Option<u64>,
        /// number of virtual cpus available for the guest
        #[argh(option)]
        pub cpus: Option<u8>,
        /// enable virtio-balloon
        #[argh(option)]
        pub virtio_balloon: Option<bool>,
        /// enable virtio-console
        #[argh(option)]
        pub virtio_console: Option<bool>,
        /// enable virtio-gpu and virtio-input
        #[argh(option)]
        pub virtio_gpu: Option<bool>,
        /// enable virtio-rng
        #[argh(option)]
        pub virtio_rng: Option<bool>,
        /// enable virtio-sound
        #[argh(option)]
        pub virtio_sound: Option<bool>,
        /// enable virtio-sound-input
        #[argh(option)]
        pub virtio_sound_input: Option<bool>,
        /// enable virtio-vsock
        #[argh(option)]
        pub virtio_vsock: Option<bool>,
        /// enable virtio-mem to allow dynamically (un)plug memory to the guest
        #[argh(option)]
        pub virtio_mem: Option<bool>,
        /// virtio-mem pluggable region size
        #[argh(option)]
        pub virtio_mem_region_size: Option<u64>,
        /// virtio-mem pluggable region alignment
        #[argh(option)]
        pub virtio_mem_region_alignment: Option<u64>,
        /// virtio-mem pluggable blocksize
        #[argh(option)]
        pub virtio_mem_block_size: Option<u64>,
        /// detach from a guest allowing it to run in the background
        #[argh(switch, short = 'd')]
        pub detach: bool,
    }
}

pub mod stop_args {
    use super::*;
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    /// Halt a running guest. Usage: rbk halt uos|aibox [-f]
    #[argh(subcommand, name = "halt")]
    pub struct StopArgs {
        /// guest to halt: uos or aibox
        #[argh(positional)]
        pub guest_type: GuestType,
        /// force stop the guest
        #[argh(switch, short = 'f')]
        pub force: bool,
    }
}

pub mod jolt_args {
    use super::*;
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    /// Jolt a guest (force halt, then kick). Usage: rbk jolt uos|aibox
    #[argh(subcommand, name = "jolt")]
    pub struct JoltArgs {
        /// guest to jolt: uos or aibox
        #[argh(positional)]
        pub guest_type: GuestType,
    }
}

pub mod attach_args {
    use super::*;
    #[derive(ArgsInfo, FromArgs, PartialEq, Debug)]
    /// Attach virtio-console (hvc0). Usage: rbk vcon uos|aibox. Ctrl+D detaches; Ctrl+C goes to the guest.
    #[argh(subcommand, name = "vcon")]
    pub struct AttachArgs {
        /// guest to attach: uos or aibox
        #[argh(positional)]
        pub guest_type: GuestType,
        /// attach via serial instead of virtio-console
        #[argh(switch)]
        pub serial: bool,
    }
}
