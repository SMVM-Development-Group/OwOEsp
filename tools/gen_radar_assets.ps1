# -----------------------------------------------------------------------------
# tools/gen_radar_assets.ps1 - erzeugt resources/RadarAssets.rc aus radar\
# (maps.json + <map>.png; Quelle: boltobserv-Projekt). Nach dem Aendern oder
# Hinzufuegen von Radarbildern erneut ausfuehren und neu bauen.
# -----------------------------------------------------------------------------
$ErrorActionPreference = 'Stop'
$root  = Split-Path -Parent $PSScriptRoot
$src   = Join-Path $root 'radar'
$out   = Join-Path $root 'resources\RadarAssets.rc'

if (-not (Test-Path (Join-Path $src 'maps.json'))) { Write-Error 'radar\maps.json fehlt.' }
$files = Get-ChildItem -Path $src -Filter '*.png' | Sort-Object Name
if (-not $files) { Write-Error 'Keine PNG-Dateien in radar gefunden.' }

$lines = @(
  '// AUTO-GENERIERT von tools/gen_radar_assets.ps1 - nicht von Hand editieren.',
  '#include <windows.h>',
  '',
  '"MAPS.JSON" RCDATA "..\\radar\\maps.json"'
)
foreach ($f in $files) {
  $res = $f.BaseName.ToUpperInvariant() + '.PNG'
  # Doppelte Backslashes: rc.exe interpretiert \a \t \n als Escape-Sequenzen
  $rel = '..\\radar\\' + $f.Name
  $lines += '"' + $res + '" RCDATA "' + $rel + '"'
}

$outDir = Split-Path -Parent $out
if (-not (Test-Path $outDir)) { New-Item -ItemType Directory -Path $outDir | Out-Null }
$lines | Set-Content -Path $out -Encoding Ascii
Write-Host ("generiert: {0} ({1} Karten + maps.json)" -f $out, $files.Count)
