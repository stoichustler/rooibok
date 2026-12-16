// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use assembly_config_schema::platform_settings::paravirtualization_config::PlatformParavirtualizationConfig;

pub(crate) struct ParavirtualizationSubsystem;

impl DefineSubsystemConfiguration<PlatformParavirtualizationConfig>
    for ParavirtualizationSubsystem
{
    fn define_configuration(
        _context: &ConfigurationContext<'_>,
        _virtualization_config: &PlatformParavirtualizationConfig,
        _builder: &mut dyn ConfigurationBuilder,
    ) -> anyhow::Result<()> {
        Ok(())
    }
}
