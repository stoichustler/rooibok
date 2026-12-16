// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use assembly_config_schema::platform_settings::memory_monitor_config::PlatformMemoryMonitorConfig;

pub(crate) struct MemoryMonitorSubsystem;
impl DefineSubsystemConfiguration<PlatformMemoryMonitorConfig> for MemoryMonitorSubsystem {
    fn define_configuration(
        _context: &ConfigurationContext<'_>,
        _memory_monitor_config: &PlatformMemoryMonitorConfig,
        _builder: &mut dyn ConfigurationBuilder,
    ) -> anyhow::Result<()> {
        Ok(())
    }
}
