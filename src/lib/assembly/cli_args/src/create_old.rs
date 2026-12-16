// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use argh::{ArgsInfo, FromArgs};
use camino::Utf8PathBuf;

/// Create a product bundle from assembled system images.
#[derive(Debug, ArgsInfo, FromArgs, PartialEq)]
#[argh(subcommand, name = "create-old")]
pub struct CreateOldArgs {
    /// product version string.
    #[argh(option)]
    pub product_version: String,

    /// product name.
    #[argh(option)]
    pub product_name: String,

    /// directory to write the product bundle into.
    #[argh(option)]
    pub out_dir: Utf8PathBuf,

    /// directory containing TUF repository keys.
    #[argh(option)]
    pub tuf_keys: Option<Utf8PathBuf>,

    /// path to the OTA manifest signing key.
    #[argh(option)]
    pub ota_manifest_key: Option<Utf8PathBuf>,

    /// path to write a gerrit image size report.
    #[argh(option)]
    pub gerrit_size_report: Option<Utf8PathBuf>,

    /// version file for the update package.
    #[argh(option)]
    pub update_package_version_file: Option<Utf8PathBuf>,

    /// epoch for the update package.
    #[argh(option)]
    pub update_package_epoch: Option<u64>,

    /// assembled system directory for slot A.
    #[argh(option)]
    pub system_a: Option<Utf8PathBuf>,

    /// assembled system directory for slot B.
    #[argh(option)]
    pub system_b: Option<Utf8PathBuf>,

    /// assembled system directory for slot R.
    #[argh(option)]
    pub system_r: Option<Utf8PathBuf>,

    /// virtual device specification files.
    #[argh(option)]
    pub virtual_device: Vec<Utf8PathBuf>,

    /// name of the recommended virtual device.
    #[argh(option)]
    pub recommended_device: Option<String>,

    /// delivery blob type for the TUF repository.
    #[argh(option)]
    pub delivery_blob_type: Option<u32>,
}
