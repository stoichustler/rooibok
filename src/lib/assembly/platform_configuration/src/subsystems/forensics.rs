// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use assembly_config_schema::platform_settings::forensics_config::ForensicsConfig;
use assembly_config_schema::platform_settings::session_config::PlatformSessionConfig;

pub(crate) struct ForensicsSubsystem;
impl DefineSubsystemConfiguration<(&ForensicsConfig, &PlatformSessionConfig)>
    for ForensicsSubsystem
{
    fn define_configuration(
        _context: &ConfigurationContext<'_>,
        _platform_config: &(&ForensicsConfig, &PlatformSessionConfig),
        _builder: &mut dyn ConfigurationBuilder,
    ) -> anyhow::Result<()> {
        Ok(())
    }
}
