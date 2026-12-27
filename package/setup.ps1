param([switch]$Remove)
$ErrorActionPreference = 'Stop'
$target = Join-Path $env:LOCALAPPDATA 'Goggles3VR'
$driver = Join-Path $target 'goggles3'
$german = (Get-UICulture).TwoLetterISOLanguageName -eq 'de'
function T($de, $en) { if ($german) { $de } else { $en } }
function Stopp($t) { Write-Host ''; Write-Host $t -ForegroundColor Red; exit 1 }

if (Get-Process -Name vrserver, vrmonitor -ErrorAction SilentlyContinue) { Stopp (T 'SteamVR läuft noch. Bitte erst den Simulator und SteamVR beenden und dann diese Datei erneut ausführen.' 'SteamVR is still running. Please close the simulator and SteamVR first, then run this file again.') }

# SteamVR schreibt seinen Ort in diese Datei, egal in welcher Steam-Bibliothek es liegt
$paths = Join-Path $env:LOCALAPPDATA 'openvr\openvrpaths.vrpath'
if (-not (Test-Path $paths)) { Stopp (T 'SteamVR wurde nicht gefunden. Bitte SteamVR über Steam installieren, einmal starten und diese Datei erneut ausführen.' 'SteamVR was not found. Please install SteamVR through Steam, start it once and run this file again.') }
$reg = $null
foreach ($r in @((Get-Content -Raw -Encoding UTF8 $paths | ConvertFrom-Json).runtime)) {
    $p = Join-Path $r 'bin\win64\vrpathreg.exe'
    if (Test-Path $p) { $reg = $p; break }
}
if (-not $reg) { Stopp (T 'SteamVR ist eingetragen, aber vrpathreg.exe fehlt. Bitte SteamVR in Steam auf Fehler überprüfen lassen.' 'SteamVR is registered, but vrpathreg.exe is missing. Please verify the SteamVR files in Steam.') }

if ($Remove) {
    & $reg removedriver $driver | Out-Null
    if (Test-Path $target) { Remove-Item -Recurse -Force $target }
    Write-Host (T 'Der Goggles-3-Treiber ist entfernt.' 'The Goggles 3 driver has been removed.') -ForegroundColor Green
    exit 0
}

$source = Join-Path $PSScriptRoot 'goggles3'
if (-not (Test-Path (Join-Path $source 'bin\win64\driver_goggles3.dll'))) { Stopp (T 'Dateien fehlen. Bitte die ZIP-Datei zuerst vollständig entpacken.' 'Files are missing. Please unpack the ZIP file completely first.') }
if (Test-Path $driver) { Remove-Item -Recurse -Force $driver }
New-Item -ItemType Directory -Force $target | Out-Null
Copy-Item -Recurse $source $driver
Get-ChildItem -Recurse -File $driver | Unblock-File
& $reg adddriver $driver | Out-Null
$known = @((Get-Content -Raw -Encoding UTF8 $paths | ConvertFrom-Json).external_drivers)
if ($known -notcontains $driver) { Stopp (T "SteamVR hat den Treiber nicht übernommen: $driver" "SteamVR did not accept the driver: $driver") }
Write-Host (T 'Fertig. Der Goggles-3-Treiber ist bei SteamVR angemeldet.' 'Done. The Goggles 3 driver is registered with SteamVR.') -ForegroundColor Green
Write-Host (T 'Jetzt die Brille einschalten, per USB-C anschließen und den Simulator starten.' 'Now turn the goggles on, connect them by USB-C and start the simulator.')
