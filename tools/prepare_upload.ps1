<#
  Prépare dist\upload : une copie des fichiers du projet à envoyer sur GitHub par le site
  (Add file > Upload files), sans ce que .gitignore exclut (compilations, paquets de release...).
  Le site accepte 100 fichiers par envoi : la copie est découpée en dossiers envoi-1, envoi-2...

  Utilisation, depuis le dossier du projet :
    powershell -ExecutionPolicy Bypass -File tools\prepare_upload.ps1
#>
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $root "dist\upload"
$maxFiles = 100        # fichiers par envoi sur le site
$maxBytes = 25MB       # taille maximale d'un fichier envoyé par le site

$git = (Get-Command git -ErrorAction SilentlyContinue).Source
if (-not $git) { $git = "$env:ProgramFiles\Git\cmd\git.exe" }
if (-not (Test-Path $git)) { throw "Git introuvable : installez Git for Windows (il sert seulement à lire .gitignore)." }

# Un dépôt vide temporaire permet de demander à Git les fichiers que .gitignore n'exclut pas,
# sans rien créer dans le dossier du projet.
$probe = Join-Path ([IO.Path]::GetTempPath()) "mistyfile-upload-probe.git"
if (Test-Path $probe) { Remove-Item $probe -Recurse -Force }
$consoleEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [Text.Encoding]::UTF8
try {
    & $git init --bare --quiet $probe
    $files = @(& $git -C $root -c core.quotePath=false --git-dir=$probe --work-tree=$root ls-files --others --exclude-standard)
    if ($LASTEXITCODE -ne 0) { throw "git ls-files a échoué." }
} finally {
    [Console]::OutputEncoding = $consoleEncoding
    if (Test-Path $probe) { Remove-Item $probe -Recurse -Force }
}

if ($files -notcontains "LICENSE") { Write-Warning "Pas de fichier LICENSE à la racine du projet : ajoutez-le avant l'envoi." }
foreach ($file in $files) {
    if ((Get-Item -LiteralPath (Join-Path $root $file)).Length -gt $maxBytes) {
        throw "$file dépasse 25 Mo : le site GitHub le refusera."
    }
}

# Découpage par élément de premier niveau (un dossier n'est jamais coupé en deux).
$batches = [Collections.Generic.List[object]]::new()
$batch = $null
foreach ($group in $files | Group-Object { ($_ -split '/')[0] } | Sort-Object Name) {
    if ($group.Count -gt $maxFiles) { throw "$($group.Name) contient $($group.Count) fichiers : plus de $maxFiles, à découper à la main." }
    if (-not $batch -or $batch.Count + $group.Count -gt $maxFiles) {
        $batch = [pscustomobject]@{ Count = 0; Files = [Collections.Generic.List[string]]::new() }
        $batches.Add($batch)
    }
    $batch.Count += $group.Count
    foreach ($file in $group.Group) { $batch.Files.Add($file) }
}

if (Test-Path $out) { Remove-Item $out -Recurse -Force }
for ($i = 0; $i -lt $batches.Count; $i++) {
    $dir = Join-Path $out "envoi-$($i + 1)"
    foreach ($file in $batches[$i].Files) {
        $dest = Join-Path $dir $file
        [void](New-Item -ItemType Directory -Force (Split-Path $dest))
        Copy-Item -LiteralPath (Join-Path $root $file) -Destination $dest
    }
}

Write-Host ""
Write-Host "Fichiers prêts dans $out ($($files.Count) fichiers) :" -ForegroundColor Green
for ($i = 0; $i -lt $batches.Count; $i++) {
    Write-Host ("  envoi-{0} : {1} fichiers" -f ($i + 1), $batches[$i].Count)
}
Write-Host ""
Write-Host "Sur GitHub, pour chaque dossier envoi-N dans l'ordre : Add file > Upload files,"
Write-Host "glissez tout son contenu (Ctrl+A dans l'Explorateur) sur la page, puis Commit changes."
