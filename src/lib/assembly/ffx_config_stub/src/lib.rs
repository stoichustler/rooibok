// Copyright 2026 The Fuchsia Authors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

//! Minimal stand-in for `ffx_config` after `src/developer/ffx` was removed.

use anyhow::{anyhow, Result};
use std::path::PathBuf;

#[derive(Clone, Debug, Default)]
pub struct EnvironmentContext;

impl EnvironmentContext {
    pub fn get<T, K>(&self, _key: K) -> Result<T>
    where
        T: Default,
    {
        Ok(T::default())
    }
}

pub fn get_host_tool(_context: &EnvironmentContext, name: impl AsRef<str>) -> Result<PathBuf> {
    Err(anyhow!("host tool {} is unavailable without ffx", name.as_ref()))
}

pub struct TestEnvBuilder;

impl TestEnvBuilder {
    pub fn build(self) -> Result<TestEnv> {
        Ok(TestEnv { context: EnvironmentContext })
    }
}

pub struct TestEnv {
    pub context: EnvironmentContext,
}

pub fn test_env() -> TestEnvBuilder {
    TestEnvBuilder
}
