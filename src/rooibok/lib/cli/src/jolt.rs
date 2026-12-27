// Copyright 2022 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

use crate::launch::LaunchResult;
use crate::platform::PlatformServices;
use anyhow::Error;
use fidl::endpoints::create_proxy;
use fidl_fuchsia_virtualization::{GuestConfig, GuestManagerProxy, GuestMarker, GuestStatus};
use guest_cli_args as arguments;
use std::fmt;

#[derive(Debug, PartialEq)]
pub enum JoltResult {
    Jolted,
    KickFailed(LaunchResult),
}

impl fmt::Display for JoltResult {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            JoltResult::Jolted => write!(f, "Guest jolted"),
            JoltResult::KickFailed(err) => write!(f, "{}", err),
        }
    }
}

pub async fn handle_jolt<P: PlatformServices>(
    services: &P,
    args: &arguments::jolt_args::JoltArgs,
) -> Result<JoltResult, Error> {
    let manager = services.connect_to_manager(args.guest_type).await?;
    jolt_guest(args.guest_type, manager).await
}

async fn jolt_guest(
    guest_type: arguments::GuestType,
    manager: GuestManagerProxy,
) -> Result<JoltResult, Error> {
    let status = manager.get_info().await?.guest_status.expect("guest status should always be set");
    if status == GuestStatus::Starting
        || status == GuestStatus::Running
        || status == GuestStatus::Stopping
    {
        manager.force_shutdown().await?;
    }

    let (_guest, guest_server_end) = create_proxy::<GuestMarker>();
    match manager.launch(GuestConfig::default(), guest_server_end).await {
        Err(fidl::Error::ClientChannelClosed { .. }) => {
            Ok(JoltResult::KickFailed(LaunchResult::RoutingError(guest_type)))
        }
        Err(err) => {
            Ok(JoltResult::KickFailed(LaunchResult::FidlError(format!(
                "Send launch message - {}",
                err
            ))))
        }
        Ok(Err(error)) => {
            Ok(JoltResult::KickFailed(LaunchResult::LaunchFailure(error.into_primitive())))
        }
        Ok(Ok(())) => Ok(JoltResult::Jolted),
    }
}

#[cfg(test)]
mod test {
    use super::*;
    use fidl::endpoints::create_proxy_and_stream;
    use fidl_fuchsia_virtualization::{GuestInfo, GuestManagerMarker};
    use fuchsia_async as fasync;
    use futures::TryStreamExt;

    #[test]
    fn jolt_running_guest_stops_then_launches() {
        let mut executor = fasync::TestExecutor::new();
        let (proxy, mut stream) = create_proxy_and_stream::<GuestManagerMarker>();

        let fut = jolt_guest(arguments::GuestType::Uos, proxy);
        futures::pin_mut!(fut);

        assert!(executor.run_until_stalled(&mut fut).is_pending());

        let responder = executor
            .run_until_stalled(&mut stream.try_next())
            .expect("future should be ready")
            .unwrap()
            .unwrap()
            .into_get_info()
            .expect("received unexpected request on stream");
        responder
            .send(&GuestInfo { guest_status: Some(GuestStatus::Running), ..Default::default() })
            .expect("failed to send response");

        assert!(executor.run_until_stalled(&mut fut).is_pending());

        let responder = executor
            .run_until_stalled(&mut stream.try_next())
            .expect("future should be ready")
            .unwrap()
            .unwrap()
            .into_force_shutdown()
            .expect("received unexpected request on stream");
        responder.send().expect("failed to send response");

        assert!(executor.run_until_stalled(&mut fut).is_pending());

        let (_config, _controller, responder) = executor
            .run_until_stalled(&mut stream.try_next())
            .expect("future should be ready")
            .unwrap()
            .unwrap()
            .into_launch()
            .expect("received unexpected request on stream");
        responder.send(Ok(())).expect("failed to send response");

        let result = executor.run_until_stalled(&mut fut).expect("future should be ready").unwrap();
        assert_eq!(result, JoltResult::Jolted);
    }

    #[test]
    fn jolt_stopped_guest_launches() {
        let mut executor = fasync::TestExecutor::new();
        let (proxy, mut stream) = create_proxy_and_stream::<GuestManagerMarker>();

        let fut = jolt_guest(arguments::GuestType::Uos, proxy);
        futures::pin_mut!(fut);

        assert!(executor.run_until_stalled(&mut fut).is_pending());

        let responder = executor
            .run_until_stalled(&mut stream.try_next())
            .expect("future should be ready")
            .unwrap()
            .unwrap()
            .into_get_info()
            .expect("received unexpected request on stream");
        responder
            .send(&GuestInfo { guest_status: Some(GuestStatus::Stopped), ..Default::default() })
            .expect("failed to send response");

        assert!(executor.run_until_stalled(&mut fut).is_pending());

        let (_config, _controller, responder) = executor
            .run_until_stalled(&mut stream.try_next())
            .expect("future should be ready")
            .unwrap()
            .unwrap()
            .into_launch()
            .expect("received unexpected request on stream");
        responder.send(Ok(())).expect("failed to send response");

        let result = executor.run_until_stalled(&mut fut).expect("future should be ready").unwrap();
        assert_eq!(result, JoltResult::Jolted);
    }

    #[test]
    fn jolt_launch_failure_is_reported() {
        let mut executor = fasync::TestExecutor::new();
        let (proxy, mut stream) = create_proxy_and_stream::<GuestManagerMarker>();

        let fut = jolt_guest(arguments::GuestType::Uos, proxy);
        futures::pin_mut!(fut);

        assert!(executor.run_until_stalled(&mut fut).is_pending());

        let responder = executor
            .run_until_stalled(&mut stream.try_next())
            .expect("future should be ready")
            .unwrap()
            .unwrap()
            .into_get_info()
            .expect("received unexpected request on stream");
        responder
            .send(&GuestInfo {
                guest_status: Some(GuestStatus::NotStarted),
                ..Default::default()
            })
            .expect("failed to send response");

        assert!(executor.run_until_stalled(&mut fut).is_pending());

        let (_config, _controller, responder) = executor
            .run_until_stalled(&mut stream.try_next())
            .expect("future should be ready")
            .unwrap()
            .unwrap()
            .into_launch()
            .expect("received unexpected request on stream");
        responder
            .send(Err(fidl_fuchsia_virtualization::GuestManagerError::StartFailure))
            .expect("failed to send response");

        let result = executor.run_until_stalled(&mut fut).expect("future should be ready").unwrap();
        assert_eq!(
            result,
            JoltResult::KickFailed(LaunchResult::LaunchFailure(
                fidl_fuchsia_virtualization::GuestManagerError::StartFailure.into_primitive()
            ))
        );
    }
}
