// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use assembly_config_capabilities::{Config, ConfigValueType};
use assembly_config_schema::platform_settings::ui_config::PlatformUiConfig;

pub(crate) struct UiSubsystem;

impl DefineSubsystemConfiguration<PlatformUiConfig> for UiSubsystem {
    fn define_configuration(
        _context: &ConfigurationContext<'_>,
        ui_config: &PlatformUiConfig,
        builder: &mut dyn ConfigurationBuilder,
    ) -> anyhow::Result<()> {
        let visual_debugging_level: u8 = ui_config.visual_debugging_level.clone().into();
        builder.set_config_capability(
            "fuchsia.ui.VisualDebuggingLevel",
            Config::new(ConfigValueType::Uint8, visual_debugging_level.into()),
        )?;
        builder.set_config_capability(
            "fuchsia.ui.EnableButtonBatonPassing",
            Config::new(ConfigValueType::Bool, false.into()),
        )?;
        builder.set_config_capability(
            "fuchsia.ui.EnableMouseBatonPassing",
            Config::new(ConfigValueType::Bool, false.into()),
        )?;
        builder.set_config_capability(
            "fuchsia.ui.EnableTouchBatonPassing",
            Config::new(ConfigValueType::Bool, false.into()),
        )?;
        // UI was removed from this tree; ignore ui.enabled.
        let _ = ui_config.enabled;
        Ok(())
    }
}
