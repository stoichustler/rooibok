// Copyright 2022 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use guest_cli_args::*;

#[fuchsia::main(logging_tags = ["rbk"])]
async fn main() -> Result<(), anyhow::Error> {
    let options: GuestOptions = argh::from_env();
    let services = guest_cli::platform::FuchsiaPlatformServices::new();

    match options.nested {
        SubCommands::Kick(kick_args) => {
            let output = guest_cli::launch::handle_launch(&services, &kick_args).await;
            if output != guest_cli::launch::LaunchResult::LaunchCompleted {
                println!("{}", output);
            }
            Ok(())
        }
        SubCommands::Info(info_args) => {
            let output = guest_cli::list::handle_list(&services, &info_args).await?;
            println!("{}", output);
            Ok(())
        }
        SubCommands::Vcon(vcon_args) => {
            let _ = guest_cli::attach::handle_attach(&services, &vcon_args).await?;
            Ok(())
        }
        SubCommands::Halt(halt_args) => {
            let output = guest_cli::stop::handle_stop(&services, &halt_args).await?;
            println!("{}", output);
            Ok(())
        }
        SubCommands::Jolt(jolt_args) => {
            let output = guest_cli::jolt::handle_jolt(&services, &jolt_args).await?;
            println!("{}", output);
            Ok(())
        }
    }
}
