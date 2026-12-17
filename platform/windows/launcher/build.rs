use std::env;
use std::path::{Path, PathBuf};

fn main() {
    println!("cargo:rerun-if-env-changed=GSR_FFI_LIB_DIR");

    let target_os = env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    let explicit_dir = env::var("GSR_FFI_LIB_DIR")
        .ok()
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty());

    if target_os != "windows" && explicit_dir.is_none() {
        return;
    }

    let manifest_dir = env::var("CARGO_MANIFEST_DIR").unwrap_or_else(|_| ".".to_string());
    let manifest_path = Path::new(&manifest_dir);

    let mut search_dir: Option<PathBuf> = explicit_dir.map(PathBuf::from);

    if search_dir.is_none() {
        let candidates = [
            "../../../build/Release",
            "../../../build/Debug",
            "../../../build",
        ];

        for rel in candidates {
            let candidate = manifest_path.join(rel);
            if candidate.join("gsr_engine_ffi.lib").exists()
                || candidate.join("libgsr_engine_ffi.dll.a").exists()
                || candidate.join("libgsr_engine_ffi.so").exists()
                || candidate.join("libgsr_engine_ffi.dylib").exists()
            {
                search_dir = Some(candidate);
                break;
            }
        }

        if search_dir.is_none() {
            for rel in candidates {
                let candidate = manifest_path.join(rel);
                if candidate.is_dir() {
                    search_dir = Some(candidate);
                    break;
                }
            }
        }
    }

    if let Some(dir) = search_dir {
        let resolved = dir.canonicalize().unwrap_or(dir);
        println!("cargo:rustc-link-search=native={}", resolved.display());
    } else {
        let fallback = manifest_path.join("../../../build/Release");
        println!("cargo:rustc-link-search=native={}", fallback.display());
    }

    println!("cargo:rustc-link-lib=dylib=gsr_engine_ffi");
}
