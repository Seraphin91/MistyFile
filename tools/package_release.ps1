# Prépare les fichiers d'une release GitHub de MistyFile, dans dist\<version>\ :
#   MistyFile-<version>-windows-x64.zip  app PC (MistyFile.exe, libwinpthread-1.dll, licences)
#   MistyFile.nro                         app Switch
#   MistyFile.cia                         app 3DS à installer sur le menu HOME
#   MistyFile.3dsx                        app 3DS pour le Homebrew Launcher
#   SHA256SUMS.txt                        empreintes SHA-256 des fichiers ci-dessus
#   notes.md                              texte de la release, tiré de CHANGELOG.md
# Les trois apps sont compilées à neuf (build-release\, switch\ et 3ds\) et les tests sont lancés.
# Musique du menu HOME : 3ds\cia\musique.wav s'il existe (tools\make_banner_sound.ps1), sinon aucune.
# 3ds\cia\son.wav, personnel, n'est jamais utilisé ici.
#
# Usage : powershell -ExecutionPolicy Bypass -File tools\package_release.ps1 [-SkipTests]
# Il faut : CLion (ou MinGW-w64 + CMake + Ninja dans le PATH), devkitPro dans C:\devkitPro (paquets
# switch-dev, 3ds-dev et 3ds-mbedtls), makerom et bannertool dans 3ds\tools\ ou dans le PATH.
param([switch]$SkipTests)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot

function Write-Step([string]$text) { Write-Host ""; Write-Host "== $text" -ForegroundColor Cyan }
function Stop-Release([string]$text) { Write-Host ""; Write-Host "ERREUR : $text" -ForegroundColor Red; exit 1 }
function Read-Text([string]$relative) { [IO.File]::ReadAllText((Join-Path $root $relative)) }
# Lance un programme externe : ses messages d'erreur ne doivent pas arrêter le script, seul son code de retour compte.
function Invoke-Native([scriptblock]$command) {
    $previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try { & $command } finally { $ErrorActionPreference = $previous }
}

# ------------------------------------------------------------------ 1. Version
Write-Step "Version"
if ((Read-Text "pc\gui\app.hpp") -notmatch 'kAppVersion\s*=\s*"(\d+\.\d+\.\d+)"') { Stop-Release "kAppVersion introuvable dans pc\gui\app.hpp" }
$version = $Matches[1]
$commas = ($version -replace '\.', ',') + ",0"
$checks = @(
    @("pc\gui\mistyfile.rc", "FILEVERSION $commas"),
    @("pc\gui\mistyfile.rc", "PRODUCTVERSION $commas"),
    @("pc\gui\mistyfile.rc", """FileVersion"", ""$version"""),
    @("pc\gui\mistyfile.rc", """ProductVersion"", ""$version"""),
    @("switch\Makefile", "APP_VERSION := $version"),
    @("switch\source\main.cpp", "kVersion = ""$version"""),
    @("3ds\source\version.hpp", "kCtrVersion = ""$version"""))
foreach ($c in $checks) {
    if (-not (Read-Text $c[0]).Contains($c[1])) { Stop-Release "$($c[0]) n'est pas en version $version (attendu : $($c[1]))" }
}
$changelog = Read-Text "CHANGELOG.md"
$section = [regex]::Match($changelog, "(?ms)^## \[$([regex]::Escape($version))\][^\n]*\n(.*?)(?=^## |\z)")
if (-not $section.Success) { Stop-Release "CHANGELOG.md n'a pas de section ## [$version]" }
Write-Host "MistyFile $version : PC, Switch et 3DS concordent."

# Identifiant Google Cloud : sans lui, la release n'aurait pas le mode Google Drive.
if (-not (Test-Path (Join-Path $root "google_client.txt"))) {
    Stop-Release "google_client.txt introuvable : la release n'aurait pas le mode Google Drive (voir docs\GOOGLE_CLOUD.md)."
}

if (Get-Command git -ErrorAction SilentlyContinue) {
    if (Test-Path (Join-Path $root ".git")) {
        # Le code secret Google ne doit jamais partir sur GitHub.
        Invoke-Native { git -C $root check-ignore -q google_client.txt } | Out-Null
        if ($LASTEXITCODE -ne 0) { Stop-Release "google_client.txt n'est pas ignoré par git (ou déjà suivi) : il ne doit jamais être publié." }
        $dirty = Invoke-Native { git -C $root status --porcelain }
        if ($dirty) { Write-Warning "Des modifications ne sont pas commitées : la release ne correspondra pas exactement au code publié." }
    }
}

# ------------------------------------------------------------------ 2. Outils
$clion = Join-Path $env:LOCALAPPDATA "Programs\CLion\bin"
if (Test-Path $clion) { $env:PATH = "$clion\mingw\bin;$clion\cmake\win\x64\bin;$clion\ninja\win\x64;$env:PATH" }
foreach ($tool in "cmake", "ninja", "g++", "strip") {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { Stop-Release "$tool introuvable : installez CLion, ou ajoutez MinGW-w64, CMake et Ninja au PATH." }
}
$mingwBin = Split-Path -Parent (Get-Command g++).Source
$bash = "C:\devkitPro\msys2\usr\bin\bash.exe"
if (-not (Test-Path $bash)) { Stop-Release "devkitPro introuvable ($bash)." }
foreach ($tool in "makerom", "bannertool") {
    if (-not (Test-Path (Join-Path $root "3ds\tools\$tool.exe")) -and -not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        Stop-Release "$tool introuvable : mettez-le dans 3ds\tools\ (voir README.md, App 3DS)."
    }
}

# ------------------------------------------------------------------ 3. App PC
Write-Step "Compilation de l'app PC (build-release)"
$build = Join-Path $root "build-release"
if (Test-Path $build) { Remove-Item -Recurse -Force $build }
Invoke-Native { cmake -S $root -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release } | Out-Null
if ($LASTEXITCODE -ne 0) { Stop-Release "configuration CMake" }
Invoke-Native { cmake --build $build }
if ($LASTEXITCODE -ne 0) { Stop-Release "compilation de l'app PC" }

# ------------------------------------------------------------------ 4. Tests
if ($SkipTests) {
    Write-Warning "Tests sautés (-SkipTests)."
} else {
    Write-Step "Tests"
    $tmp = Join-Path $env:TEMP "mistyfile-release-tests"
    if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
    foreach ($test in "mistyfile-selftest", "mistyfile-uitest", "mistyfile-uitest-3ds") {
        $dir = Join-Path $tmp $test
        New-Item -ItemType Directory -Force $dir | Out-Null
        Write-Host "$test..."
        Invoke-Native { & (Join-Path $build "$test.exe") $dir } | Select-Object -Last 1
        if ($LASTEXITCODE -ne 0) { Stop-Release "$test a échoué (relancez-le seul pour voir le détail)" }
    }
    Remove-Item -Recurse -Force $tmp
}

# ------------------------------------------------------------------ 5. App Switch
Write-Step "Compilation de l'app Switch"
$switchDir = Join-Path $root "switch"
$msysDir = "/" + $switchDir.Substring(0, 1).ToLower() + ($switchDir.Substring(2) -replace '\\', '/')
$env:CHERE_INVOKING = "1"
$env:MSYSTEM = "MSYS"
Invoke-Native { & $bash -lc "cd '$msysDir' && make clean >/dev/null && make -j4" }
if ($LASTEXITCODE -ne 0) { Stop-Release "compilation de l'app Switch" }

# ------------------------------------------------------------------ 6. App 3DS
Write-Step "Compilation de l'app 3DS"
$ctrDir = Join-Path $root "3ds"
$msysDir = "/" + $ctrDir.Substring(0, 1).ToLower() + ($ctrDir.Substring(2) -replace '\\', '/')
$sound = "cia/silence.wav"
if (Test-Path (Join-Path $ctrDir "cia\musique.wav")) { $sound = "cia/musique.wav" }
Invoke-Native { & $bash -lc "cd '$msysDir' && make clean >/dev/null && make -j4 cia SON=$sound" }
if ($LASTEXITCODE -ne 0) { Stop-Release "compilation de l'app 3DS" }

# ------------------------------------------------------------------ 7. Paquet
Write-Step "Paquet"
$dist = Join-Path $root "dist\$version"
if (Test-Path $dist) { Remove-Item -Recurse -Force $dist }
$name = "MistyFile-$version-windows-x64"
$stage = Join-Path $dist $name
New-Item -ItemType Directory -Force (Join-Path $stage "licenses") | Out-Null

Copy-Item (Join-Path $build "MistyFile.exe") $stage
Invoke-Native { strip --strip-all (Join-Path $stage "MistyFile.exe") }  # retire les symboles de débogage
if ($LASTEXITCODE -ne 0) { Stop-Release "strip de MistyFile.exe" }
$dll = Join-Path $build "libwinpthread-1.dll"
if (-not (Test-Path $dll)) { $dll = Join-Path $mingwBin "libwinpthread-1.dll" }
if (-not (Test-Path $dll)) { Stop-Release "libwinpthread-1.dll introuvable" }
Copy-Item $dll $stage

if (Test-Path (Join-Path $root "LICENSE")) {
    Copy-Item (Join-Path $root "LICENSE") (Join-Path $stage "LICENSE.txt")
} else {
    Write-Warning "Pas de fichier LICENSE à la racine du projet : le zip part sans la licence de MistyFile."
}
Copy-Item (Join-Path $root "THIRD_PARTY_NOTICES.md") $stage
Copy-Item (Join-Path $root "third_party\imgui\LICENSE.txt") (Join-Path $stage "licenses\imgui.txt")
$winpthreads = Join-Path $mingwBin "..\licenses\winpthreads\COPYING"
if (Test-Path $winpthreads) {
    Copy-Item $winpthreads (Join-Path $stage "licenses\winpthreads.txt")
} else {
    Write-Warning "Licence de winpthreads introuvable ($winpthreads)."
}

# Zip fait à la main : CreateFromDirectory de PowerShell 5.1 écrit des chemins avec « \ »,
# mal lus par 7-Zip, macOS et Linux. Ici, chemins standard avec « / ».
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$zip = Join-Path $dist "$name.zip"
$archive = [IO.Compression.ZipFile]::Open($zip, [IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($file in Get-ChildItem $stage -Recurse -File | Sort-Object FullName) {
        $entry = "$name/" + $file.FullName.Substring($stage.Length + 1).Replace('\', '/')
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $file.FullName, $entry, [IO.Compression.CompressionLevel]::Optimal)
    }
} finally {
    $archive.Dispose()
}
Remove-Item -Recurse -Force $stage
Copy-Item (Join-Path $switchDir "MistyFile.nro") $dist
Copy-Item (Join-Path $ctrDir "MistyFile.cia") $dist
Copy-Item (Join-Path $ctrDir "MistyFile.3dsx") $dist

$sums = foreach ($file in Get-ChildItem $dist -File | Where-Object { $_.Extension -in ".zip", ".nro", ".cia", ".3dsx" } | Sort-Object Name) {
    "{0}  {1}" -f (Get-FileHash $file.FullName -Algorithm SHA256).Hash.ToLower(), $file.Name
}
$utf8 = New-Object Text.UTF8Encoding $false
[IO.File]::WriteAllText((Join-Path $dist "SHA256SUMS.txt"), ($sums -join "`n") + "`n", $utf8)
[IO.File]::WriteAllText((Join-Path $dist "notes.md"), $section.Groups[1].Value.Trim() + "`n", $utf8)

# ------------------------------------------------------------------ 8. Résumé
Write-Step "Release $version prête dans dist\$version"
Get-ChildItem $dist -File | Sort-Object Name | ForEach-Object { "{0,-40} {1,8:N0} Ko" -f $_.Name, [math]::Ceiling($_.Length / 1KB) }
Write-Host ""
Write-Host "Sur GitHub : tag v$version, texte = notes.md, fichiers joints = le zip, le .nro, le .cia, le .3dsx et SHA256SUMS.txt."
if ($sound -eq "cia/silence.wav") { Write-Host "Menu HOME de la 3DS : sans musique (pas de 3ds\cia\musique.wav)." }
else { Write-Host "Menu HOME de la 3DS : avec 3ds\cia\musique.wav." }
