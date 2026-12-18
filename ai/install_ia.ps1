# Installs the AI studio inside this folder: two Python environments under runtime\ and the models under models\.
# Run it with instalar_ia.bat. ASCII only, because Windows PowerShell misreads UTF-8 without BOM.
# -DataRoot: where to write. The Microsoft Store version passes its data folder, because its own folder is read-only.
# -SinVoces: video only (Montaje 2.0): no voice synthesis or cloning; the song itself is the audio.
param([string]$DataRoot, [switch]$SinVoces)
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$app = $PSScriptRoot
$root = if ($DataRoot) { $DataRoot } else { $app }
New-Item -ItemType Directory -Force -Path $root | Out-Null
Set-Location -LiteralPath $root
# Montaje C++ has no Python of its own: without the editor's Python, the portable one below is downloaded.
$base = Join-Path $app "runtime\python\python.exe"

$data = Join-Path $root "data"
$tmp = Join-Path $data "tmp"
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$env:TEMP = $tmp
$env:TMP = $tmp
$env:PIP_CACHE_DIR = Join-Path $data "pip-cache"
$env:PIP_CONFIG_FILE = "nul"
$env:PIP_USER = "0"
$env:PIP_DISABLE_PIP_VERSION_CHECK = "1"
$env:PYTHONNOUSERSITE = "1"
$env:PYTHONUTF8 = "1"
$env:PYTHONPATH = $app
if ($DataRoot) { $env:MONTAJE_HOME = $root }
$env:HF_HOME = Join-Path $root "models\huggingface"
$env:HF_HUB_CACHE = Join-Path $root "models\huggingface\hub"
Remove-Item Env:PYTHONHOME, Env:CONDA_PREFIX -ErrorAction SilentlyContinue

function Run-Checked($exe, [string[]]$arguments, $what) {
    & $exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)." }
}

# A packaged build may ship a reduced Python without venv or ensurepip. The editor keeps using it untouched;
# the AI environments are then built from a complete portable Python kept in runtime\python-ia.
# Same download as install.ps1.
$pythonUrl = "https://github.com/astral-sh/python-build-standalone/releases/download/20261026/cpython-3.13.18%2B20261026-x86_64-pc-windows-msvc-install_only_stripped.tar.gz"
$pythonSha = "7369f7a35f261222a6ac8b3a87c1c88eeebee8af945d85346202591a64038dd3"

function Test-CanCreateEnvironments($python) {
    $lib = Join-Path (Split-Path -Parent $python) "Lib"
    return (Test-Path -LiteralPath (Join-Path $lib "venv\__init__.py")) -and
        (Test-Path -LiteralPath (Join-Path $lib "venv\scripts\nt\venvlauncher.exe")) -and
        (Test-Path -LiteralPath (Join-Path $lib "ensurepip\__init__.py"))
}

# A Store update moves the package to a new folder, which would break environments made from its Python.
if ($DataRoot -or -not (Test-CanCreateEnvironments $base)) {
    $full = Join-Path $root "runtime\python-ia"
    $base = Join-Path $full "python\python.exe"
    if (-not (Test-CanCreateEnvironments $base)) {
        Write-Host "This build's Python cannot create environments. Downloading a complete one for the AI (22 MB)..."
        New-Item -ItemType Directory -Force -Path $full | Out-Null
        $archive = Join-Path $tmp "python.tar.gz"
        Invoke-WebRequest -Uri $pythonUrl -OutFile $archive -UseBasicParsing
        $hash = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLower()
        if ($hash -ne $pythonSha) { throw "The Python download is corrupt: checksum does not match." }
        # System32 tar on purpose: a tar from Git or Cygwin in PATH misreads C:\ paths.
        & "$env:SystemRoot\System32\tar.exe" -xzf $archive -C $full
        if ($LASTEXITCODE -ne 0) { throw "Could not unpack Python (tar exit code $LASTEXITCODE)." }
        Remove-Item -LiteralPath $archive
    }
}

$ia = Join-Path $root "runtime\ia\Scripts\python.exe"
$voz = Join-Path $root "runtime\voz\Scripts\python.exe"
if (-not (Test-Path -LiteralPath $ia)) {
    Write-Host "Creating the AI environment..."
    Run-Checked $base @("-s", "-m", "venv", (Join-Path $root "runtime\ia")) "Creating the environment"
}

# Newest CUDA build first: it also covers the most recent cards. Older ones are tried if unavailable.
$installed = $false
foreach ($cuda in @("cu132", "cu130", "cu128", "cu126")) {
    Write-Host "Installing PyTorch for GPU ($cuda, about 3 GB)..."
    & $ia -m pip install --quiet torch torchvision torchaudio --index-url "https://download.pytorch.org/whl/$cuda"
    if ($LASTEXITCODE -eq 0) { $installed = $true; break }
}
if (-not $installed) { throw "Could not install PyTorch with GPU support." }

Write-Host "Installing the video, voice and lip sync libraries..."
Run-Checked $ia @("-m", "pip", "install", "--quiet", "-r", (Join-Path $app "requirements-ia.txt")) "Installing libraries"

# Sound for AI videos (MMAudio) and voice separation for singing lip sync (Demucs): their own script, which only uses
# prebuilt packages and keeps this PyTorch and NumPy (MMAudio's own requirements would try to compile an old NumPy).
Write-Host "Installing MMAudio and Demucs..."
# Run in this same PowerShell (no "powershell" on PATH is needed); a failure there must not stop the rest.
try {
    & (Join-Path $app "instalar_sonido_ia.ps1") -DataRoot $root
} catch {
    Write-Host "MMAudio/Demucs could not be installed now: $($_.Exception.Message)"
    Write-Host "Run instalar_sonido_ia.bat later."
}
$ErrorActionPreference = "Stop"

if (-not $SinVoces) {
# Cloned voices with a Spain Spanish accent (F5-TTS castellano). Without its web interface and training extras, which
# would pull in hundreds of MB the editor never uses.
Write-Host "Installing the Spain Spanish voice engine..."
Run-Checked $ia @("-m", "pip", "install", "--quiet", "--no-deps", "f5-tts==1.1.22") "Installing F5-TTS"
Run-Checked $ia @("-m", "pip", "install", "--quiet", "accelerate", "datasets", "ema_pytorch", "wandb", "x_transformers",
    "torchdiffeq", "vocos", "pydub", "audioop-lts", "librosa", "matplotlib", "pypinyin", "rjieba", "torchcodec",
    "soundfile", "unidecode", "tomli") "Installing F5-TTS libraries"

}

# ComfyUI is the video engine. Its code goes to runtime\comfyui and it runs in the AI environment, sharing PyTorch.
# Same version as montaje\ai\catalog.py (COMFY_VERSION).
$comfyVersion = "0.44.2"
$comfyUrl = "https://github.com/comfyanonymous/ComfyUI/archive/refs/tags/v$comfyVersion.zip"
$comfy = Join-Path $root "runtime\comfyui"
$comfyStamp = Join-Path $comfy "montaje_version.txt"
$comfyHave = if (Test-Path -LiteralPath $comfyStamp) { (Get-Content -LiteralPath $comfyStamp -Raw).Trim() } else { "" }
if ($comfyHave -ne $comfyVersion) {
    Write-Host "Downloading ComfyUI $comfyVersion..."
    $archive = Join-Path $tmp "comfyui.zip"
    Invoke-WebRequest -Uri $comfyUrl -OutFile $archive -UseBasicParsing
    $unpack = Join-Path $tmp "comfyui"
    if (Test-Path -LiteralPath $unpack) { Remove-Item -LiteralPath $unpack -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $unpack | Out-Null
    & "$env:SystemRoot\System32\tar.exe" -xf $archive -C $unpack
    if ($LASTEXITCODE -ne 0) { throw "Could not unpack ComfyUI (tar exit code $LASTEXITCODE)." }
    Remove-Item -LiteralPath $archive
    $inner = Get-ChildItem -LiteralPath $unpack -Directory | Select-Object -First 1
    if (-not $inner -or -not (Test-Path -LiteralPath (Join-Path $inner.FullName "main.py"))) { throw "The ComfyUI download is not what was expected." }
    if (Test-Path -LiteralPath $comfy) { Remove-Item -LiteralPath $comfy -Recurse -Force }
    Move-Item -LiteralPath $inner.FullName -Destination $comfy
    Remove-Item -LiteralPath $unpack -Recurse -Force
    Set-Content -LiteralPath $comfyStamp -Value $comfyVersion -Encoding ASCII
}
Write-Host "Installing ComfyUI's libraries..."
Run-Checked $ia @("-m", "pip", "install", "--quiet", "-r", (Join-Path $comfy "requirements.txt")) "Installing ComfyUI"

# ComfyUI-GGUF loads the compressed Wan 2.2 14B used by the Maxima profile (4 steps). Pinned to one commit, same as
# montaje\ai\catalog.py (COMFY_GGUF_COMMIT). It lives in ComfyUI's custom_nodes folder under data\comfyui.
$ggufCommit = "6ea2651e7df66d7585f6ffee804b20e92fb38b8a"
$nodes = Join-Path $root "data\comfyui\custom_nodes"
$gguf = Join-Path $nodes "ComfyUI-GGUF"
$ggufStamp = Join-Path $gguf "montaje_version.txt"
$ggufHave = if (Test-Path -LiteralPath $ggufStamp) { (Get-Content -LiteralPath $ggufStamp -Raw).Trim() } else { "" }
if ($ggufHave -ne $ggufCommit) {
    Write-Host "Downloading ComfyUI-GGUF..."
    New-Item -ItemType Directory -Force -Path $nodes | Out-Null
    $archive = Join-Path $tmp "comfyui-gguf.zip"
    Invoke-WebRequest -Uri "https://github.com/city96/ComfyUI-GGUF/archive/$ggufCommit.zip" -OutFile $archive -UseBasicParsing
    $unpack = Join-Path $tmp "comfyui-gguf"
    if (Test-Path -LiteralPath $unpack) { Remove-Item -LiteralPath $unpack -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $unpack | Out-Null
    & "$env:SystemRoot\System32\tar.exe" -xf $archive -C $unpack
    if ($LASTEXITCODE -ne 0) { throw "Could not unpack ComfyUI-GGUF (tar exit code $LASTEXITCODE)." }
    Remove-Item -LiteralPath $archive
    $inner = Get-ChildItem -LiteralPath $unpack -Directory | Select-Object -First 1
    if (-not $inner -or -not (Test-Path -LiteralPath (Join-Path $inner.FullName "nodes.py"))) { throw "The ComfyUI-GGUF download is not what was expected." }
    if (Test-Path -LiteralPath $gguf) { Remove-Item -LiteralPath $gguf -Recurse -Force }
    Move-Item -LiteralPath $inner.FullName -Destination $gguf
    Remove-Item -LiteralPath $unpack -Recurse -Force
    Set-Content -LiteralPath $ggufStamp -Value $ggufCommit -Encoding ASCII
}
Run-Checked $ia @("-m", "pip", "install", "--quiet", "gguf>=0.13.0") "Installing GGUF support"

if (-not $SinVoces) {
# Voice cloning pins older libraries than the video model, so it gets its own environment.
# It shares PyTorch through a .pth file instead of downloading 3 GB again.
if (-not (Test-Path -LiteralPath $voz)) {
    Write-Host "Creating the voice cloning environment..."
    Run-Checked $base @("-s", "-m", "venv", (Join-Path $root "runtime\voz")) "Creating the environment"
}
$shared = Join-Path $root "runtime\ia\Lib\site-packages"
Set-Content -LiteralPath (Join-Path $root "runtime\voz\Lib\site-packages\montaje_torch.pth") -Value $shared -Encoding ASCII
Run-Checked $voz @("-m", "pip", "install", "--quiet", "-r", (Join-Path $app "requirements-voz.txt")) "Installing voice libraries"
Run-Checked $voz @("-m", "pip", "install", "--quiet", "--no-deps", "chatterbox-tts==0.1.7") "Installing voice cloning"

}

Write-Host ""
Write-Host "Checking the GPU..."
Run-Checked $ia @("-s", "-m", "montaje.ai.check") "GPU check"

Write-Host ""
Write-Host "Downloading the models into models\ (about 70 GB; it can be stopped and resumed)..."
$what = if ($SinVoces) { "--what=video,lipsync" } else { "--what=voices,lipsync,transcribe,video" }
Run-Checked $ia @("-s", "-m", "montaje.ai.check", "--download", $what) "Downloading models"

Write-Host ""
Write-Host "Installed. Open Montaje and go to the Estudio IA panel."
