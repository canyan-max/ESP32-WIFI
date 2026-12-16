#!/usr/bin/env bash

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    printf 'Source this script in Git Bash: source "%s"\n' "$0" >&2
    exit 1
fi

idf.py() {
    # ESP-IDF uses the native Windows toolchain in this installation.
    '/c/Program Files/PowerShell/7/pwsh.exe' \
        -NoLogo -NoProfile -CommandWithArgs '
            $ErrorActionPreference = "Stop"
            $env:MSYSTEM = $null
            . "D:/software_config/esp-idf/activate.ps1"
            & python (Join-Path $env:IDF_PATH "tools/idf.py") @args
            exit $LASTEXITCODE
        ' "$@"
}
