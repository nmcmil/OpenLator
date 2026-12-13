// SPDX-License-Identifier: BSD-3-Clause
fn main() {
    println!("cargo:rerun-if-changed=Native/CoreAPI");
    println!("cargo:rerun-if-changed=Native/TestPatternCore");
    cc::Build::new()
        .include("Native/CoreAPI/include")
        .include("Native/TestPatternCore/include")
        .file("Native/CoreAPI/openlator_core.c")
        .file("Native/TestPatternCore/openemu_test_pattern_core.c")
        .flag_if_supported("-std=c11")
        .compile("openemu_core_api");
    println!("cargo:rustc-link-lib=m");
    if std::env::var_os("CARGO_FEATURE_NATIVE_UI").is_some() {
        println!("cargo:rerun-if-changed=Native/LinuxPlatform");
        println!("cargo:rerun-if-changed=Native/Transport");
        let mut native = cc::Build::new();
        native
            .include("Native/LinuxPlatform/include")
            .define("_GNU_SOURCE", None)
            .flag_if_supported("-std=c11")
            .warnings(false);
        let mut packages = Vec::new();
        for name in [
            "gtk4",
            "libadwaita-1",
            "luma-ui-1",
            "epoxy",
            "libpipewire-0.3",
            "sdl3",
            "libcurl",
        ] {
            let package = pkg_config::Config::new()
                .cargo_metadata(false)
                .probe(name)
                .unwrap_or_else(|error| {
                    panic!("Missing native development interface {name}: {error}")
                });
            for path in &package.include_paths {
                native.include(path);
            }
            for (key, value) in &package.defines {
                native.define(key, value.as_deref());
            }
            packages.push(package);
        }
        for name in [
            "openlator_platform",
            "openlator_ui",
            "openlator_tv",
            "openemu_touch_controls",
            "openemu_skin_view",
            "openemu_skin_editor",
            "openemu_frame_mailbox",
            "openemu_artwork",
            "openemu_cover_flow",
            "openemu_scroll_fade",
            "openemu_pipewire_output",
            "openemu_sdl_gamepads",
            "openemu_abi_probe",
        ] {
            native.file(format!("Native/LinuxPlatform/{name}.c"));
        }
        native.file("Native/Transport/openemu_http.c");
        native.compile("openemu_native_ui");
        // Emit system dependencies after the static facade. --as-needed otherwise
        // drops image/GLib libraries when a consumer only uses PNG output.
        for package in packages {
            for path in package.link_paths {
                println!("cargo:rustc-link-search=native={}", path.display());
            }
            for library in package.libs {
                println!("cargo:rustc-link-lib={library}");
            }
            for path in package.link_files {
                println!("cargo:rustc-link-arg={}", path.display());
            }
            for arguments in package.ld_args {
                println!("cargo:rustc-link-arg=-Wl,{}", arguments.join(","));
            }
        }
        println!("cargo:rustc-link-lib=pthread");
    }
}
