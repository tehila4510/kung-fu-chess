# Dual-process smoke: 1 Auth + 1 Edge (Step 3 MVP).
# Requires: built KungFuChessServer.exe, Redis, Postgres, SESSION_TICKET_SECRET.
#
# Usage (from repo root):
#   .\scripts\smoke-edge-auth.ps1
#   .\scripts\smoke-edge-auth.ps1 -Start

param(
    [switch]$Start,
    [string]$RedisUrl = "redis://127.0.0.1:6379",
    [string]$AuthId = "auth-1",
    [string]$EdgeId = "edge-1",
    [int]$AuthPort = 9003,
    [int]$EdgePort = 9002
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root "build\KungFuChessServer.exe"

Write-Host "=== Kung Fu Chess Step 3 dual-process smoke ===" -ForegroundColor Cyan
Write-Host "Repo: $root"
Write-Host ""
Write-Host "1) Redis must be reachable at $RedisUrl"
Write-Host "2) Postgres users DB + SESSION_TICKET_SECRET (see .env.example)"
Write-Host "3) Build once: .\build.bat server   (produces $exe)"
Write-Host ""
Write-Host "Auth process (no clients):"
Write-Host "  `$env:SERVER_ROLE='auth'"
Write-Host "  `$env:CONTAINER_ID='$AuthId'"
Write-Host "  `$env:REDIS_URL='$RedisUrl'"
Write-Host "  `$env:WS_PORT='$AuthPort'"
Write-Host "  $exe"
Write-Host ""
Write-Host "Edge process (clients connect here):"
Write-Host "  `$env:SERVER_ROLE='edge'"
Write-Host "  `$env:CONTAINER_ID='$EdgeId'"
Write-Host "  `$env:AUTH_CONTAINER_ID='$AuthId'"
Write-Host "  `$env:REDIS_URL='$RedisUrl'"
Write-Host "  `$env:WS_PORT='$EdgePort'"
Write-Host "  $exe"
Write-Host ""
Write-Host "Client: connect to ws://127.0.0.1:$EdgePort"
Write-Host "  AUTH user pass -> PLAY (or CREATE_ROOM / JOIN_ROOM) -> BIND_ROOM -> moves"
Write-Host ""
Write-Host "CI stays on SERVER_ROLE=monolith via .\build.bat server-test"
Write-Host ""

if (-not $Start) {
    exit 0
}

if (-not (Test-Path $exe)) {
    Write-Error "Missing $exe - run .\build.bat server first (or compile server target)."
}

function Start-RoleProcess {
    param(
        [hashtable]$EnvMap,
        [string]$Title
    )
    Write-Host "Starting $Title..." -ForegroundColor Green
    $argList = @()
    foreach ($key in $EnvMap.Keys) {
        Set-Item -Path "Env:$key" -Value $EnvMap[$key]
    }
    Start-Process -FilePath $exe -WorkingDirectory $root -WindowStyle Normal
}

$authEnv = @{
    SERVER_ROLE = "auth"
    CONTAINER_ID = $AuthId
    REDIS_URL = $RedisUrl
    WS_PORT = "$AuthPort"
}
$edgeEnv = @{
    SERVER_ROLE = "edge"
    CONTAINER_ID = $EdgeId
    AUTH_CONTAINER_ID = $AuthId
    REDIS_URL = $RedisUrl
    WS_PORT = "$EdgePort"
}

Start-RoleProcess -EnvMap $authEnv -Title "Auth ($AuthId) :$AuthPort"
Start-Sleep -Seconds 1
Start-RoleProcess -EnvMap $edgeEnv -Title "Edge ($EdgeId) :$EdgePort"
Write-Host "Started Auth + Edge. Connect clients to port $EdgePort." -ForegroundColor Green
