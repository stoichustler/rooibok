// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use assembly_config_schema::platform_settings::media_config::PlatformMediaConfig;

pub(crate) struct MediaSubsystem;
impl DefineSubsystemConfiguration<PlatformMediaConfig> for MediaSubsystem {
    fn define_configuration(
        _context: &ConfigurationContext<'_>,
        _media_config: &PlatformMediaConfig,
        _builder: &mut dyn ConfigurationBuilder,
    ) -> anyhow::Result<()> {
        Ok(())
    }
}
