// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use argh::{ArgsInfo, FromArgs};
use camino::Utf8PathBuf;

/// Create an update package from assembled system images.
#[derive(Debug, ArgsInfo, FromArgs, PartialEq)]
#[argh(subcommand, name = "create-update")]
pub struct CreateUpdateArgs {
    /// partitions config directory.
    #[argh(option)]
    pub partitions: Utf8PathBuf,

    /// directory to write the update package outputs into.
    #[argh(option)]
    pub outdir: Utf8PathBuf,

    /// directory to write intermediate files into.
    #[argh(option)]
    pub gendir: Utf8PathBuf,

    /// board name asserted by the update package.
    #[argh(option)]
    pub board_name: String,

    /// anti-rollback epoch.
    #[argh(option)]
    pub epoch: u64,

    /// file containing the update version string.
    #[argh(option)]
    pub version_file: Utf8PathBuf,

    /// repository host to rewrite package URLs to.
    #[argh(option)]
    pub rewrite_default_repo: Option<String>,

    /// assembled system directory for slot A.
    #[argh(option)]
    pub system_a: Option<Utf8PathBuf>,

    /// assembled system directory for slot B.
    #[argh(option)]
    pub system_b: Option<Utf8PathBuf>,

    /// assembled system directory for slot R.
    #[argh(option)]
    pub system_r: Option<Utf8PathBuf>,

    /// published name of the update package.
    #[argh(option)]
    pub update_package_name: Option<String>,

    /// published name of the subpackage blobs package.
    #[argh(option)]
    pub subpackage_blobs_package_name: Option<String>,
}
