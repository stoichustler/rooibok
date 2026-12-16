// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::host_tools::NoopToolProvider;
use anyhow::{Context, Result};
use assembled_system::{AssembledSystem, Image, PackagesMetadata};
use assembly_cli_args::CreateUpdateArgs;
use assembly_container::AssemblyContainer;
use assembly_partitions_config::PartitionsConfig;
use assembly_subpackage_blobs_package::SubpackageBlobsPackageBuilder;
use assembly_tool::ToolProvider;
use assembly_update_package::{Slot, UpdatePackageBuilder};
use assembly_update_packages_manifest::UpdatePackagesManifest;
use epoch::EpochFile;
use fuchsia_pkg::PackageManifest;
use fuchsia_url::RepositoryUrl;
use std::fs;

/// Create an update package from assembled system images.
pub fn create_update(args: CreateUpdateArgs) -> Result<()> {
    let CreateUpdateArgs {
        partitions,
        outdir,
        gendir,
        board_name,
        epoch,
        version_file,
        rewrite_default_repo,
        system_a,
        system_b: _,
        system_r,
        update_package_name,
        subpackage_blobs_package_name,
    } = args;

    fs::create_dir_all(&outdir).with_context(|| format!("Creating outdir: {outdir}"))?;
    fs::create_dir_all(&gendir).with_context(|| format!("Creating gendir: {gendir}"))?;

    let partitions_config = PartitionsConfig::from_dir(&partitions)
        .with_context(|| format!("Loading partitions config: {partitions}"))?;

    let mut builder = UpdatePackageBuilder::new(
        partitions_config,
        board_name,
        version_file,
        EpochFile::Version1 { epoch },
        &outdir,
    );
    builder.set_gendir(gendir.clone());
    builder.skip_size_check(true);
    if let Some(name) = update_package_name {
        builder.set_name(name);
    }

    let mut packages = UpdatePackagesManifest::default();
    let mut subpackage_builder = SubpackageBlobsPackageBuilder::default();

    if let Some(path) = system_a {
        let system = AssembledSystem::from_dir(&path)
            .with_context(|| format!("Loading assembled system A: {path}"))?;
        add_packages_from_system(&system, &mut packages, &mut subpackage_builder)?;
        builder.add_slot_images(Slot::Primary(system));
    }
    if let Some(path) = system_r {
        let system = AssembledSystem::from_dir(&path)
            .with_context(|| format!("Loading assembled system R: {path}"))?;
        add_packages_from_system(&system, &mut packages, &mut subpackage_builder)?;
        builder.add_slot_images(Slot::Recovery(system));
    }

    if let Some(repo) = rewrite_default_repo {
        let url = RepositoryUrl::parse_host(repo.clone())
            .with_context(|| format!("Parsing repository host: {repo}"))?;
        packages.set_repository(url.clone());
        builder.set_repository(url);
    }

    let subpackage_dir = outdir.join("subpackage_blobs");
    fs::create_dir_all(&subpackage_dir)
        .with_context(|| format!("Creating subpackage blobs dir: {subpackage_dir}"))?;
    let subpackage_name =
        subpackage_blobs_package_name.unwrap_or_else(|| "subpackage_blobs".to_string());
    let subpackage_results = subpackage_builder
        .build(&subpackage_dir, &gendir, subpackage_name, subpackage_dir.join("meta.far"))
        .context("Building subpackage blobs package")?;
    packages.add_by_manifest(&subpackage_results.manifest)?;
    builder.add_packages(packages);

    let tools: Box<dyn ToolProvider> = Box::new(NoopToolProvider::default());
    builder.build(tools).context("Building update package")?;

    for name in ["board", "epoch.json", "images.json", "packages.json"] {
        let src = gendir.join("update").join(name);
        if src.exists() {
            fs::copy(&src, gendir.join(name))
                .with_context(|| format!("Copying {name} into gendir"))?;
        }
    }

    Ok(())
}

fn add_packages_from_system(
    system: &AssembledSystem,
    packages: &mut UpdatePackagesManifest,
    subpackage_builder: &mut SubpackageBlobsPackageBuilder,
) -> Result<()> {
    let mut extract = |packages_metadata: &PackagesMetadata| -> Result<()> {
        let PackagesMetadata { base, cache } = packages_metadata;
        for package in base.metadata.iter().chain(cache.metadata.iter()) {
            let manifest = PackageManifest::try_load_from(&package.manifest)
                .with_context(|| format!("Reading package manifest: {}", package.manifest))?;
            packages.add_by_manifest(&manifest)?;
            subpackage_builder.add_subpackages_from_package(manifest)?;
        }
        Ok(())
    };

    for image in &system.images {
        match image {
            Image::FxfsSparse { contents, .. } | Image::BlobFS { contents, .. } => {
                extract(&contents.packages)?;
            }
            _ => {}
        }
    }
    Ok(())
}
