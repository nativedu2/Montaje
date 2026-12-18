# Installs MMAudio (sound for AI videos) and Demucs (separates the voice of a song, for lip sync in videoclips)
# into the existing AI environment, without touching its PyTorch or NumPy. ASCII only.
# Only prebuilt wheels are used: nothing is compiled, so no Visual Studio is needed.
param([string]$DataRoot)
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$root = $DataRoot
if (-not $root) {
    foreach ($c in @($PSScriptRoot, (Split-Path -Parent $PSScriptRoot), (Join-Path $env:LOCALAPPDATA "Programs\Montaje"))) {
        if ($c -and (Test-Path -LiteralPath (Join-Path $c "runtime\ia\Scripts\python.exe"))) { $root = $c; break }
    }
}
if (-not $root) { throw "AI environment not found (runtime\ia). Install the AI studio first or pass -DataRoot <folder>." }
$ia = Join-Path $root "runtime\ia\Scripts\python.exe"
if (-not (Test-Path -LiteralPath $ia)) { throw "Install the AI studio first (runtime\ia is missing in $root)." }
Write-Host "AI environment: $root"
$tmp = Join-Path $root "data\tmp"
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$env:TEMP = $tmp
$env:TMP = $tmp
$env:PIP_DISABLE_PIP_VERSION_CHECK = "1"
$env:PYTHONNOUSERSITE = "1"
$env:PYTHONUTF8 = "1"
$env:PYTHONIOENCODING = "utf-8"
Remove-Item Env:PYTHONHOME -ErrorAction SilentlyContinue

# What is installed now must stay: PyTorch with CUDA and NumPy are pinned during these installs.
$freeze = Join-Path $tmp "montaje_keep.txt"
& $ia -c "import importlib.metadata as m; names={(d.metadata['Name'] or '').lower(): d.version for d in m.distributions()}; print('\n'.join(n + '==' + names[n] for n in ('torch','torchvision','torchaudio','numpy') if n in names))" | Set-Content -LiteralPath $freeze -Encoding ASCII
Write-Host "Keeping:"; Get-Content -LiteralPath $freeze | ForEach-Object { Write-Host "  $_" }

function Add-Wheels([string[]]$names) {
    foreach ($n in $names) {
        & $ia -m pip install --quiet --only-binary=:all: --constraint $freeze $n
        if ($LASTEXITCODE -ne 0) { Write-Host "  (skipped $($n): no ready-made package for this Python)" }
    }
}

Write-Host "Installing MMAudio (sound for AI videos)..."
& $ia -m pip install --quiet --no-deps --no-build-isolation "https://github.com/hkchengrex/MMAudio/archive/refs/heads/main.zip"
if ($LASTEXITCODE -ne 0) {
    # Some pip versions still want to build metadata in isolation; the code is pure Python, so it is safe either way.
    & $ia -m pip install --quiet --no-deps "https://github.com/hkchengrex/MMAudio/archive/refs/heads/main.zip"
    if ($LASTEXITCODE -ne 0) { throw "Could not install MMAudio (exit code $LASTEXITCODE)." }
}
Add-Wheels @("torchdiffeq", "einops", "hydra-core", "colorlog", "open_clip_torch", "timm", "tensordict", "nitrous-ema",
             "safetensors", "librosa", "soundfile", "python-dotenv", "tqdm", "av", "huggingface_hub", "requests")

Write-Host "Installing Demucs (voice separation for singing lip sync)..."
& $ia -m pip install --quiet --no-deps demucs
if ($LASTEXITCODE -ne 0) { throw "Could not install Demucs (exit code $LASTEXITCODE)." }
Add-Wheels @("dora-search", "julius", "openunmix", "lameenc", "pyyaml", "omegaconf", "retrying", "treetable", "submitit")

Write-Host "Checking..."
& $ia -c "import torch, numpy; print('  PyTorch', torch.__version__, '| CUDA:', torch.cuda.is_available(), '| NumPy', numpy.__version__); import mmaudio; print('  MMAudio OK'); import demucs.pretrained, demucs.apply; print('  Demucs OK')"
if ($LASTEXITCODE -ne 0) { throw "Something is still missing: copy the lines above and send them." }
Write-Host ""
Write-Host "MMAudio and Demucs installed. Their models (about 4.5 GB) download the first time you use them."
