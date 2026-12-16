// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use assembly_config_schema::platform_settings::fonts_config::FontsConfig;

pub(crate) struct FontsSubsystem;
impl DefineSubsystemConfiguration<FontsConfig> for FontsSubsystem {
    fn define_configuration(
        _context: &ConfigurationContext<'_>,
        _fonts_config: &FontsConfig,
        _builder: &mut dyn ConfigurationBuilder,
    ) -> anyhow::Result<()> {
        Ok(())
    }
}
