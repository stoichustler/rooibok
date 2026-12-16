// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use assembly_config_capabilities::{Config, ConfigValueType};
use assembly_config_schema::platform_settings::starnix_config::PlatformStarnixConfig;

pub(crate) struct StarnixSubsystem;
impl DefineSubsystemConfiguration<PlatformStarnixConfig> for StarnixSubsystem {
    fn define_configuration(
        context: &ConfigurationContext<'_>,
        starnix_config: &PlatformStarnixConfig,
        builder: &mut dyn ConfigurationBuilder,
    ) -> anyhow::Result<()> {
        // Starnix was removed from this tree; ignore starnix.enabled.
        let _ = starnix_config.enabled;
        builder.set_config_capability(
            "fuchsia.starnix.mcu.ExpectReady",
            Config::new(ConfigValueType::Bool, false.into()),
        )?;
        let _ = context;
        Ok(())
    }
}
