// SPDX-License-Identifier: BSD-3-Clause
//! Explicit bounded HTTPS downloads through system libcurl. No TLS stack or
//! asynchronous runtime is embedded in the app; callers own background work.
use crate::{Result, cancellation::Cancellation, invalid, native_raw as raw, storage::AtomicFile};
use std::{
    ffi::{CStr, CString, c_char, c_void},
    os::{fd::AsRawFd, unix::ffi::OsStrExt},
    path::Path,
};
pub fn download(
    url: &str,
    destination: &Path,
    maximum: u64,
    cancellation: &Cancellation,
) -> Result<()> {
    download_with_ca(url, destination, maximum, cancellation, None)
}
fn download_with_ca(
    url: &str,
    destination: &Path,
    maximum: u64,
    cancellation: &Cancellation,
    certificate_authorities: Option<&Path>,
) -> Result<()> {
    download_config(
        url,
        destination,
        maximum,
        45000,
        cancellation,
        certificate_authorities,
    )
}
pub fn download_with_timeout(
    url: &str,
    destination: &Path,
    maximum: u64,
    timeout: std::time::Duration,
    cancellation: &Cancellation,
) -> Result<()> {
    let milliseconds = timeout.as_millis();
    if milliseconds == 0 || milliseconds > 45000 {
        return Err(invalid("Invalid download timeout."));
    }
    download_config(
        url,
        destination,
        maximum,
        milliseconds as u32,
        cancellation,
        None,
    )
}
/// As download_with_timeout, trusting a private certificate authority when given
/// (the loopback test fixture).
pub(crate) fn download_trusting(
    url: &str,
    destination: &Path,
    maximum: u64,
    timeout: std::time::Duration,
    cancellation: &Cancellation,
    certificate_authorities: Option<&Path>,
) -> Result<()> {
    let milliseconds = timeout.as_millis();
    if milliseconds == 0 || milliseconds > 45000 {
        return Err(invalid("Invalid download timeout."));
    }
    download_config(
        url,
        destination,
        maximum,
        milliseconds as u32,
        cancellation,
        certificate_authorities,
    )
}
fn download_config(
    url: &str,
    destination: &Path,
    maximum: u64,
    timeout_ms: u32,
    cancellation: &Cancellation,
    certificate_authorities: Option<&Path>,
) -> Result<()> {
    cancellation.check()?;
    if url.len() > 8192
        || !url
            .get(..8)
            .is_some_and(|scheme| scheme.eq_ignore_ascii_case("https://"))
    {
        return Err(invalid("Choose a valid HTTPS download address."));
    }
    if maximum == 0 || maximum > 256 * 1024 * 1024 {
        return Err(invalid("Invalid download size limit."));
    }
    let url = CString::new(url)?;
    let authorities = certificate_authorities
        .map(|path| CString::new(path.as_os_str().as_bytes()))
        .transpose()?;
    let mut output = AtomicFile::new(destination)?;
    let mut error = [0 as c_char; 1024];
    // SAFETY: strings, descriptor, context and diagnostic buffer stay alive for
    // synchronous transfer. C writes but never closes the descriptor; callback
    // only reads a live atomic token and cannot call application/GTK code.
    let success = unsafe {
        raw::oe_http_get(
            url.as_ptr(),
            output.writer().as_raw_fd(),
            maximum,
            timeout_ms,
            authorities
                .as_ref()
                .map_or(std::ptr::null(), |path| path.as_ptr()),
            Some(cancelled),
            (cancellation as *const Cancellation).cast_mut().cast(),
            error.as_mut_ptr(),
            error.len(),
        )
    };
    cancellation.check()?;
    if success == 0 {
        // SAFETY: C always initializes and NUL-terminates nonempty diagnostics.
        let message = unsafe { CStr::from_ptr(error.as_ptr()) }.to_string_lossy();
        return Err(invalid(if message.is_empty() {
            "Download failed.".into()
        } else {
            message.into_owned()
        }));
    }
    output.publish()
}
unsafe extern "C" fn cancelled(context: *mut c_void) -> i32 {
    // SAFETY: download borrows this token until the synchronous C call returns.
    i32::from(unsafe { &*context.cast::<Cancellation>() }.is_cancelled())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    #[ignore = "requires the loopback TLS fixture; run Scripts/test-native-http.sh"]
    fn https_fixture() {
        let base = std::env::var("OE_HTTP_FIXTURE_URL").expect("Run Scripts/test-native-http.sh");
        let ca = std::env::var_os("OE_HTTP_FIXTURE_CA").expect("Missing fixture CA");
        let ca = Path::new(&ca);
        let directory = crate::TestDirectory::new();
        let destination = directory.0.join("download.bin");
        let token = Cancellation::default();
        for endpoint in ["ok", "redirect"] {
            download_with_ca(
                &format!("{base}/{endpoint}"),
                &destination,
                1024,
                &token,
                Some(ca),
            )
            .unwrap();
            assert_eq!(
                std::fs::read(&destination).unwrap(),
                b"synthetic download payload"
            );
        }
        for endpoint in ["big", "stream", "empty", "missing", "plain-redirect"] {
            std::fs::write(&destination, b"previous complete file").unwrap();
            assert!(
                download_with_ca(
                    &format!("{base}/{endpoint}"),
                    &destination,
                    32,
                    &token,
                    Some(ca)
                )
                .is_err()
            );
            assert_eq!(
                std::fs::read(&destination).unwrap(),
                b"previous complete file"
            );
        }
        assert!(
            download(&format!("{base}/ok"), &destination, 1024, &token).is_err(),
            "Untrusted fixture certificate was accepted"
        );
        assert_eq!(
            std::fs::read(&destination).unwrap(),
            b"previous complete file"
        );
        let cancel = token.clone();
        let interrupter = std::thread::spawn(move || {
            std::thread::sleep(std::time::Duration::from_millis(100));
            cancel.cancel();
        });
        let result = download_with_ca(
            &format!("{base}/slow"),
            &destination,
            65536,
            &token,
            Some(ca),
        );
        interrupter.join().unwrap();
        let error = result.unwrap_err();
        assert_eq!(
            error.downcast_ref::<std::io::Error>().unwrap().kind(),
            std::io::ErrorKind::Interrupted
        );
        assert_eq!(
            std::fs::read(&destination).unwrap(),
            b"previous complete file"
        );
        assert_eq!(
            std::fs::read_dir(&directory.0).unwrap().count(),
            1,
            "Staged download files leaked"
        );
    }
}
