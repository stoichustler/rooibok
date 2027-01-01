// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use anyhow::{Result, anyhow};
use assembly_tool::{Tool, ToolCommandLog, ToolProvider};
use std::path::PathBuf;

/// Tool provider that errors if a host tool is requested.
#[derive(Clone, Default)]
pub struct NoopToolProvider {
    log: ToolCommandLog,
}

impl ToolProvider for NoopToolProvider {
    fn get_tool(&self, name: &str) -> Result<Box<dyn Tool>> {
        Err(anyhow!("host tool {name} is not available"))
    }

    fn get_tool_with_path(&self, path: PathBuf) -> Result<Box<dyn Tool>> {
        Err(anyhow!("host tool {} is not available", path.display()))
    }

    fn log(&self) -> &ToolCommandLog {
        &self.log
    }
}
