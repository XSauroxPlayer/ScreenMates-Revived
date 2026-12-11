@echo off
rem Builds ruffle_flash.dll (32-bit, like the mates) with Rust 1.100 (rust-toolchain.toml).
rem Needs: the Ruffle sources in ..\third_party\ruffle and a Java runtime for Ruffle's ActionScript library
rem (a portable one in ..\third_party\jre is used when present; nothing is installed).
setlocal
cd /d "%~dp0"
for /d %%j in ("..\third_party\jre\*") do set "PATH=%%~fj\bin;%PATH%"
cargo build --release --target i686-pc-windows-msvc %* || exit /b 1
echo target\i686-pc-windows-msvc\release\ruffle_flash.dll
