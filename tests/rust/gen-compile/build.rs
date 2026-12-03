//! Writes symbols.gen.rs (and settings.gen.rs, when there is a settings.toml)
//! into OUT_DIR with `anvil gen --lang rust`, and both files of
//! `--lang rust-sdk` into OUT_DIR/sdk.
//! `ANVIL` names the anvil executable (default: `anvil` on the PATH).
use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn main() {
    println!("cargo:rerun-if-changed=symbols.toml");
    println!("cargo:rerun-if-changed=settings.toml");
    println!("cargo:rerun-if-env-changed=ANVIL");
    let anvil = env::var_os("ANVIL").unwrap_or_else(|| "anvil".into());
    let out = PathBuf::from(env::var_os("OUT_DIR").expect("cargo sets OUT_DIR"));
    let mut command = Command::new(&anvil);
    command.args(["gen", "--lang", "rust", "symbols.toml"]);
    if Path::new("settings.toml").exists() {
        command.args(["--settings", "settings.toml"]);
    }
    let status = command.arg(&out).status().unwrap_or_else(|error| {
        panic!("cannot run {anvil:?}: {error}; put anvil on the PATH or set ANVIL to its path")
    });
    assert!(status.success(), "anvil gen failed: {status}");

    let sdk = out.join("sdk");
    let mut command = Command::new(&anvil);
    command.args(["gen", "--lang", "rust-sdk", "symbols.toml"]);
    if Path::new("settings.toml").exists() {
        command.args(["--settings", "settings.toml"]);
    }
    let status = command
        .arg(&sdk)
        .status()
        .unwrap_or_else(|error| panic!("cannot run {anvil:?}: {error}"));
    assert!(
        status.success(),
        "anvil gen --lang rust-sdk failed: {status}"
    );

    // This crate includes both files, and a crate exports the symbols
    // fingerprint once: the SDK copy keeps the static without its export.
    let sdk_file = sdk.join("symbols.gen.rs");
    let text = std::fs::read_to_string(&sdk_file).expect("anvil gen wrote sdk/symbols.gen.rs");
    let export = "#[unsafe(no_mangle)]\npub static anvil_symbols_fingerprint";
    assert!(
        text.contains(export),
        "anvil gen --lang rust-sdk wrote no fingerprint export"
    );
    let text = text.replace(export, "pub static anvil_symbols_fingerprint");
    std::fs::write(&sdk_file, text).expect("cannot write sdk/symbols.gen.rs");
}
