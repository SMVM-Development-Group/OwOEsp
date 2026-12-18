# -----------------------------------------------------------------------------
# tools/gen_collision_assets.ps1 - erzeugt collision\<map>.bin (ECHTE Map-
# Kollision aus den CS2-VPKs) + resources\CollisionAssets.rc.
#
# Pipeline je Map:
#   <CS2>\game\csgo\maps\<map>.vpk
#     -> VRF-CLI (ValveResourceFormat) exportiert die Map-Physik
#       (maps/<map>/world_physics.vmdl_c) als glTF-GLB
#     -> tools\glb2collide.cs rastert Boeden (bis 8 Layer je 64u-Zelle) +
#       Wand-Intervalle (blockieren den Flug) -> collision\<map>.bin
#
# Danach: resources\CollisionAssets.rc ist aktuell -> OwOEsp neu bauen.
# Die Bins werden per RCDATA in die EXE eingebettet (Fallback zur Laufzeit:
# Datei collision\<map>.bin neben der EXE).
#
# Voraussetzungen: CS2 installiert; dotnet SDK >= 10 (fuer tools\glb2collide.cs);
# Internet nur beim ERSTEN Lauf (VRF-CLI ~50 MB -> tools\.vrf\).
# -----------------------------------------------------------------------------
param(
    [string]$Cs2MapsDir = '',   # ...\Counter-Strike Global Offensive\game\csgo\maps
    [string]$VrfCli     = '',   # optionaler Pfad zu Source2Viewer-CLI.exe
    [switch]$KeepGlb            # Zwischen-GLBs behalten (Debug, sehr gross!)
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

$maps = @('de_ancient','de_anubis','de_cache','de_dust2','de_inferno',
          'de_mirage','de_nuke','de_overpass','de_train','de_vertigo')

function Find-Cs2Maps {
    $cands = New-Object System.Collections.Generic.List[string]
    $cands.Add('C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game\csgo\maps')
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    if ($steam) {
        $cands.Add((Join-Path $steam 'steamapps\common\Counter-Strike Global Offensive\game\csgo\maps'))
        $lf = Join-Path $steam 'steamapps\libraryfolders.vdf'
        if (Test-Path $lf) {
            foreach ($line in Get-Content $lf) {
                if ($line -match '"path"\s+"([^"]+)"') {
                    $lib = $matches[1] -replace '\\\\', '\'
                    $cands.Add((Join-Path $lib 'steamapps\common\Counter-Strike Global Offensive\game\csgo\maps'))
                }
            }
        }
    }
    foreach ($c in $cands) {
        if (Test-Path (Join-Path $c 'de_dust2.vpk')) { return $c }
    }
    return $null
}

function Ensure-VrfCli {
    param([string]$Explicit)
    if ($Explicit) {
        if (Test-Path $Explicit) { return $Explicit }
        Write-Error "VRF-CLI nicht gefunden: $Explicit"
    }
    $cache = Join-Path $PSScriptRoot '.vrf'
    $exe = Join-Path $cache 'cli-windows-x64\Source2Viewer-CLI.exe'
    if (Test-Path $exe) { return $exe }
    New-Item -ItemType Directory -Force -Path $cache | Out-Null
    Write-Host 'VRF-CLI fehlt - lade cli-windows-x64.zip von GitHub (ValveResourceFormat)...'
    $rel = Invoke-RestMethod -Uri 'https://api.github.com/repos/ValveResourceFormat/ValveResourceFormat/releases/latest' -TimeoutSec 60
    $asset = $rel.assets | Where-Object name -eq 'cli-windows-x64.zip'
    if (-not $asset) { Write-Error 'cli-windows-x64.zip im GitHub-Release nicht gefunden.' }
    $zip = Join-Path $cache 'cli.zip'
    Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $zip -TimeoutSec 1800
    Expand-Archive -Path $zip -DestinationPath (Join-Path $cache 'cli-windows-x64') -Force
    Remove-Item $zip -Force
    if (-not (Test-Path $exe)) { Write-Error 'VRF-CLI-Entpacken fehlgeschlagen.' }
    return $exe
}

if (-not $Cs2MapsDir) { $Cs2MapsDir = Find-Cs2Maps }
if (-not $Cs2MapsDir) { Write-Error 'CS2-Installation nicht gefunden - -Cs2MapsDir "<...>\game\csgo\maps" angeben.' }
Write-Host ("CS2-Maps: {0}" -f $Cs2MapsDir)
$vrf = Ensure-VrfCli -Explicit $VrfCli

$tmp = Join-Path $env:TEMP 'owoesp_collision'
New-Item -ItemType Directory -Force -Path $tmp, (Join-Path $root 'collision') | Out-Null

foreach ($m in $maps) {
    $vpk = Join-Path $Cs2MapsDir ($m + '.vpk')
    if (-not (Test-Path $vpk)) { Write-Warning ("{0}: VPK fehlt - uebersprungen" -f $m); continue }
    Remove-Item (Join-Path $tmp 'maps') -Recurse -Force -ErrorAction SilentlyContinue
    Write-Host ("[{0}] exportiere Physik-Modell..." -f $m)
    & $vrf -i $vpk -o $tmp -f ("maps/{0}/world_physics.vmdl_c" -f $m) -d --gltf_export_format glb | Out-Null
    # VRF legt mit -d eine Ordnerstruktur an: <tmp>\maps\<map>\world_physics[_physics].glb
    # (world_physics.glb = 236-B-Render-Stub, world_physics_physics.glb = Kollisionsnetz).
    # Daher rekursiv suchen und die groesste GLB nehmen.
    $glb = Get-ChildItem $tmp -Recurse -Filter '*.glb' |
           Where-Object { $_.Length -gt 100000 } |
           Sort-Object Length -Descending | Select-Object -First 1
    if (-not $glb) { Write-Warning ("{0}: kein Physik-GLB exportiert" -f $m); continue }
    Push-Location $PSScriptRoot
    try {
        dotnet run glb2collide.cs -- $glb.FullName (Join-Path $root ("collision\{0}.bin" -f $m)) 64 auto
    } finally {
        Pop-Location
    }
    if (-not $KeepGlb) { Remove-Item (Join-Path $tmp 'maps') -Recurse -Force -ErrorAction SilentlyContinue }
}

# -- resources\CollisionAssets.rc generieren ----------------------------------
$bins = Get-ChildItem (Join-Path $root 'collision') -Filter '*.bin' | Sort-Object Name
if (-not $bins) { Write-Error 'Keine .bin-Dateien in collision\ erzeugt.' }
$lines = @(
    '// AUTO-GENERIERT von tools/gen_collision_assets.ps1 - nicht von Hand editieren.',
    '#include <windows.h>',
    ''
)
foreach ($b in $bins) {
    $res = 'COLL_' + $b.BaseName.ToUpperInvariant() + '.BIN'
    # Doppelte Backslashes: rc.exe interpretiert \a \t \n als Escape-Sequenzen
    $lines += '"' + $res + '" RCDATA "..\\collision\\' + $b.Name + '"'
}
$out = Join-Path $root 'resources\CollisionAssets.rc'
$lines | Set-Content -Path $out -Encoding Ascii
Write-Host ("generiert: {0} ({1} Karten)" -f $out, $bins.Count)
