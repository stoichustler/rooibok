// Copyright 2023 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::subsystems::prelude::*;
use anyhow::{Context, Result, anyhow};

use assembly_config_capabilities::{Config, ConfigValueType};
use assembly_config_schema::platform_settings::timekeeper_config::TimekeeperConfig;

pub(crate) struct TimekeeperSubsystem;
impl DefineSubsystemConfiguration<TimekeeperConfig> for TimekeeperSubsystem {
    fn define_configuration(
        context: &ConfigurationContext<'_>,
        config: &TimekeeperConfig,
        builder: &mut dyn ConfigurationBuilder,
    ) -> Result<()> {
        // This is an experimental feature that we want to deploy with care.
        // We originally wanted to deploy on eng builds as well, but it proved
        // to be confusing for debugging.
        //
        // See: b/308199171
        let utc_start_at_startup =
            context.board_config.provides_feature("fuchsia::utc_start_at_startup");

        // Soft crypto boards don't yet have crypto support, so we exit timekeeper
        // early instead of having it crash repeatedly.
        //
        // See: b/299320231
        let early_exit = context.board_config.provides_feature("fuchsia::soft_crypto");

        // Some e2e tests need to change Timekeeper behavior at runtime. This setting
        // allows Timekeeper to serve an endpoint for such runtime behavior changes.
        // Only eng builds are allowed to have this feature.
        let serve_test_protocols = config.serve_test_protocols;
        let use_persistent_storage = config.use_persistent_storage;

        // See:
        // https://fuchsia.dev/fuchsia-src/contribute/governance/rfcs/0115_build_types?hl=en#definitions
        if serve_test_protocols && *context.build_type != BuildType::Eng {
            return Err(anyhow!(
                "`serve_test_protocols==true` is only allowed in `eng` builds, see RFC 0115"
            ));
        }

        // Gives Timekeeper some mutable persistent storage ("data").
        //
        // `serve_test_protocols` is gating this capability because historically it also was
        // used to gate persistent storage. `use_persistent_storage` is a direct setting.
        if serve_test_protocols || use_persistent_storage {
            builder.platform_bundle("timekeeper_persistence");
        }

        let has_aml_timer = context.board_config.provides_feature("fuchsia::aml-hrtimer");

        // If set, Timekeeper will serve `fuchsia.time.alarms` and will connect
        // to the appropriate hardware device to do so.
        //
        // At the moment the flag is set only if all conditions are met, i.e. the functionality
        // is requested, and the underlying driver is available.
        //
        // The same information is offered as a config capability to other components.
        let serve_fuchsia_time_alarms = config.serve_fuchsia_time_alarms && has_aml_timer;
        builder.set_config_capability(
            "fuchsia.time.config.HasWakeAlarms",
            //TODO: b/416081776 - replace `true` with serve_fuchsia_time_alarms.
            Config::new(ConfigValueType::Bool, true.into()),
        )?;

        // Adds hrtimer routing only for boards that have hardware support for
        // doing so.
        if serve_fuchsia_time_alarms {
            // For all devices.
            builder.platform_bundle("timekeeper_wake_alarms");
        }

        // Always on counter is used instead of a persistent RTC on some platforms.
        let has_always_on_counter =
            context.board_config.provides_feature("fuchsia::always_on_counter");

        // The always on counter is useless without persistent storage to persist the
        // counter values as would be done in an RTC chip.
        let use_always_on_counter = has_always_on_counter && use_persistent_storage;

        // Allows Timekeeper to short-circuit RTC driver detection at startup.
        let has_real_time_clock = context.board_config.provides_feature("fuchsia::real_time_clock")
            || use_always_on_counter;

        // Refer to //src/sys/time/timekeeper/config.shard.cml
        // for details.
        builder.set_config_capability(
            "fuchsia.time.config.WritableUTCTime",
            Config::new(ConfigValueType::Bool, config.serve_fuchsia_time_external_adjust.into()),
        )?;

        // Headless qemu virt: skip timekeeper/httpsdate packages (they need
        // deleted connectivity crates). Keep config capabilities only.
        let _ = (
            utc_start_at_startup,
            early_exit,
            has_real_time_clock,
            use_always_on_counter,
            serve_test_protocols,
            serve_fuchsia_time_alarms,
            config,
        );

        Ok(())
    }
}
