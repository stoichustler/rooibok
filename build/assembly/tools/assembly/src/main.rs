// Copyright 2025 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

mod create_old;
mod create_system;
mod create_update;
mod host_tools;
mod product;

use anyhow::Result;
use argh::FromArgs;
use assembly_cli_args::{CreateOldArgs, CreateSystemArgs, CreateUpdateArgs, ProductArgs};

/// Command-line arguments for executing assembly.
#[derive(FromArgs)]
struct Args {
    #[argh(subcommand)]
    command: Subcommand,
}

#[derive(FromArgs)]
#[argh(subcommand)]
#[allow(clippy::large_enum_variant)]
enum Subcommand {
    Product(ProductArgs),
    CreateSystem(CreateSystemArgs),
    CreateOld(CreateOldArgs),
    CreateUpdate(CreateUpdateArgs),
}

#[fuchsia_async::run_singlethreaded]
async fn main() -> Result<()> {
    let args: Args = argh::from_env();

    match args.command {
        Subcommand::Product(args) => product::assemble(args),
        Subcommand::CreateSystem(args) => create_system::create_system(args).await,
        Subcommand::CreateOld(args) => create_old::create_old(args).await,
        Subcommand::CreateUpdate(args) => create_update::create_update(args),
    }
}
