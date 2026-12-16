// Copyright 2022 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use assembly_config_capabilities::{Config, ConfigNestedValueType, ConfigValueType};
use assembly_config_schema::platform_settings::diagnostics_config::DiagnosticsConfig;
use assembly_config_schema::platform_settings::storage_config::StorageConfig;

pub(crate) struct DiagnosticsSubsystemConfig<'a> {
    pub diagnostics: &'a DiagnosticsConfig,
    pub storage: &'a StorageConfig,
}

pub(crate) struct DiagnosticsSubsystem;
impl<'a> DefineSubsystemConfiguration<DiagnosticsSubsystemConfig<'a>> for DiagnosticsSubsystem {
    fn define_configuration(
        context: &ConfigurationContext<'_>,
        config: &DiagnosticsSubsystemConfig<'a>,
        builder: &mut dyn ConfigurationBuilder,
    ) -> anyhow::Result<()> {
        let diagnostics = config.diagnostics;
        let _ = config.storage;

        if !diagnostics.no_console
            && matches!(context.build_type, BuildType::Eng | BuildType::UserDebug)
        {
            builder.platform_bundle("console");
        }

        builder.set_config_capability(
            "fuchsia.diagnostics.ExceptionHandlerAvailable",
            Config::new(ConfigValueType::Bool, false.into()),
        )?;
        builder.set_config_capability(
            "fuchsia.diagnostics.BindServices",
            Config::new(ConfigValueType::Bool, false.into()),
        )?;
        builder.set_config_capability(
            "fuchsia.diagnostics.LogsMaxCachedOriginalBytes",
            Config::new(ConfigValueType::Uint64, (4 * 1024 * 1024).into()),
        )?;
        builder.set_config_capability(
            "fuchsia.diagnostics.MaximumConcurrentSnapshotsPerReader",
            Config::new(ConfigValueType::Uint64, 4.into()),
        )?;
        builder.set_config_capability(
            "fuchsia.diagnostics.AllowSerialLogs",
            Config::new(
                ConfigValueType::Vector {
                    nested_type: ConfigNestedValueType::String { max_size: 150 },
                    max_count: 512,
                },
                diagnostics.additional_serial_log_components.clone().into(),
            ),
        )?;
        builder.set_config_capability(
            "fuchsia.diagnostics.DenySerialLogs",
            Config::new(
                ConfigValueType::Vector {
                    nested_type: ConfigNestedValueType::String { max_size: 150 },
                    max_count: 512,
                },
                diagnostics.additional_denied_serial_log_components.clone().into(),
            ),
        )?;
        let interests: Vec<String> = diagnostics
            .component_log_initial_interests
            .iter()
            .map(|interest| interest.for_structured_config())
            .collect();
        builder.set_config_capability(
            "fuchsia.diagnostics.ComponentInitialInterests",
            Config::new(
                ConfigValueType::Vector {
                    nested_type: ConfigNestedValueType::String { max_size: 200 },
                    max_count: 512,
                },
                interests.into(),
            ),
        )?;
        Ok(())
    }
}
