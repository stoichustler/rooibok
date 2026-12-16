// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use anyhow::Result;
use assembly_config_schema::platform_settings::setui_config::SetUiConfig;

pub(crate) struct SetUiSubsystem;
impl DefineSubsystemConfiguration<SetUiConfig> for SetUiSubsystem {
    fn define_configuration(
        _context: &ConfigurationContext<'_>,
        _config: &SetUiConfig,
        _builder: &mut dyn ConfigurationBuilder,
    ) -> Result<()> {
        Ok(())
    }
}
