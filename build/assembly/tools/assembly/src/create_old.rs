// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::host_tools::NoopToolProvider;
use anyhow::{Context, Result};
use assembled_system::AssembledSystem;
use assembly_cli_args::CreateOldArgs;
use assembly_container::AssemblyContainer;
use assembly_partitions_config::Slot as PartitionSlot;
use assembly_tool::ToolProvider;
use product_bundle::{DeliveryBlobType, ProductBundleBuilder};
use sdk_metadata::VirtualDevice;

/// Create a product bundle from assembled system images.
pub async fn create_old(args: CreateOldArgs) -> Result<()> {
    let CreateOldArgs {
        product_version,
        product_name,
        out_dir,
        tuf_keys,
        ota_manifest_key,
        gerrit_size_report,
        update_package_version_file,
        update_package_epoch,
        system_a,
        system_b,
        system_r,
        virtual_device,
        recommended_device,
        delivery_blob_type,
    } = args;

    let mut builder = ProductBundleBuilder::new(product_name, product_version);

    if let Some(path) = system_a {
        let system = AssembledSystem::from_dir(&path)
            .with_context(|| format!("Loading assembled system A: {path}"))?;
        builder = builder.system(system, PartitionSlot::A);
    }
    if let Some(path) = system_b {
        let system = AssembledSystem::from_dir(&path)
            .with_context(|| format!("Loading assembled system B: {path}"))?;
        builder = builder.system(system, PartitionSlot::B);
    }
    if let Some(path) = system_r {
        let system = AssembledSystem::from_dir(&path)
            .with_context(|| format!("Loading assembled system R: {path}"))?;
        builder = builder.system(system, PartitionSlot::R);
    }

    for path in virtual_device {
        let file_name = path.file_name().context("virtual device filename")?;
        let device = VirtualDevice::try_load_from(&path)
            .with_context(|| format!("Loading virtual device: {path}"))?;
        builder = builder.virtual_device(file_name, device);
    }
    if let Some(name) = recommended_device {
        builder = builder.recommended_virtual_device(name);
    }

    if let Some(version_file) = update_package_version_file {
        builder = builder.update_package(
            version_file,
            update_package_epoch.unwrap_or(0),
            ota_manifest_key,
        );
    }

    if let Some(path) = gerrit_size_report {
        builder = builder.gerrit_size_report(path);
    }

    if let Some(tuf_keys) = tuf_keys {
        let blob_type = match delivery_blob_type {
            Some(value) => DeliveryBlobType::try_from(value)
                .with_context(|| format!("Invalid delivery blob type: {value}"))?,
            None => DeliveryBlobType::Type1,
        };
        builder = builder.repository(blob_type, tuf_keys);
    }

    builder = builder.skip_size_check(true);
    let tools: Box<dyn ToolProvider> = Box::new(NoopToolProvider::default());
    builder.build(tools, out_dir).await?;
    Ok(())
}
