// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

//! Host tokio adapters. Replaces deleted `ffx` `netext` for qemu virt.

use futures::stream::Stream;
use std::io;
use std::pin::Pin;
use std::task::{Context, Poll};
use tokio::net::{TcpListener, TcpStream};

/// Wrap a tokio I/O type as `futures::io` AsyncRead/AsyncWrite.
pub struct TokioAsyncWrapper<T>(pub T);

impl<T: tokio::io::AsyncRead + Unpin> futures::io::AsyncRead for TokioAsyncWrapper<T> {
    fn poll_read(
        mut self: Pin<&mut Self>,
        cx: &mut Context<'_>,
        buf: &mut [u8],
    ) -> Poll<io::Result<usize>> {
        let mut read_buf = tokio::io::ReadBuf::new(buf);
        match Pin::new(&mut self.0).poll_read(cx, &mut read_buf) {
            Poll::Ready(Ok(())) => Poll::Ready(Ok(read_buf.filled().len())),
            Poll::Ready(Err(e)) => Poll::Ready(Err(e)),
            Poll::Pending => Poll::Pending,
        }
    }
}

impl<T: tokio::io::AsyncWrite + Unpin> futures::io::AsyncWrite for TokioAsyncWrapper<T> {
    fn poll_write(
        mut self: Pin<&mut Self>,
        cx: &mut Context<'_>,
        buf: &[u8],
    ) -> Poll<io::Result<usize>> {
        Pin::new(&mut self.0).poll_write(cx, buf)
    }

    fn poll_flush(mut self: Pin<&mut Self>, cx: &mut Context<'_>) -> Poll<io::Result<()>> {
        Pin::new(&mut self.0).poll_flush(cx)
    }

    fn poll_close(mut self: Pin<&mut Self>, cx: &mut Context<'_>) -> Poll<io::Result<()>> {
        Pin::new(&mut self.0).poll_shutdown(cx)
    }
}

/// Same wrapper; host fuchsia-async already runs on tokio.
pub type MultithreadedTokioAsyncWrapper<T> = TokioAsyncWrapper<T>;

pub trait TokioAsyncReadExt: Sized {
    fn into_futures_stream(self) -> TokioAsyncWrapper<Self>;
    fn into_multithreaded_futures_stream(self) -> MultithreadedTokioAsyncWrapper<Self>;
}

impl<T> TokioAsyncReadExt for T
where
    T: tokio::io::AsyncRead + tokio::io::AsyncWrite + Unpin,
{
    fn into_futures_stream(self) -> TokioAsyncWrapper<Self> {
        TokioAsyncWrapper(self)
    }

    fn into_multithreaded_futures_stream(self) -> MultithreadedTokioAsyncWrapper<Self> {
        TokioAsyncWrapper(self)
    }
}

pub struct TcpListenerStream(pub TcpListener);

impl Stream for TcpListenerStream {
    type Item = io::Result<TcpStream>;

    fn poll_next(self: Pin<&mut Self>, cx: &mut Context<'_>) -> Poll<Option<Self::Item>> {
        match self.get_mut().0.poll_accept(cx) {
            Poll::Ready(Ok((stream, _))) => Poll::Ready(Some(Ok(stream))),
            Poll::Ready(Err(e)) => Poll::Ready(Some(Err(e))),
            Poll::Pending => Poll::Pending,
        }
    }
}

pub struct TcpListenerRefStream<'a>(pub &'a mut TcpListener);

impl<'a> Stream for TcpListenerRefStream<'a> {
    type Item = io::Result<TcpStream>;

    fn poll_next(self: Pin<&mut Self>, cx: &mut Context<'_>) -> Poll<Option<Self::Item>> {
        match self.get_mut().0.poll_accept(cx) {
            Poll::Ready(Ok((stream, _))) => Poll::Ready(Some(Ok(stream))),
            Poll::Ready(Err(e)) => Poll::Ready(Some(Err(e))),
            Poll::Pending => Poll::Pending,
        }
    }
}
