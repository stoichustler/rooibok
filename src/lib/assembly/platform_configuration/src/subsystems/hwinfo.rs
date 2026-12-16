// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use assembly_config_schema::product_settings::ProductInfoConfig;

pub(crate) struct HwinfoSubsystem;
impl DefineSubsystemConfiguration<Option<ProductInfoConfig>> for HwinfoSubsystem {
    fn define_configuration(
        _context: &ConfigurationContext<'_>,
        _config: &Option<ProductInfoConfig>,
        _builder: &mut dyn ConfigurationBuilder,
    ) -> anyhow::Result<()> {
        Ok(())
    }
}
