# Remember Me: one Ryujinx run (playbooks\emu-run.ps1) with RenderDoc captures of Ryujinx's own Vulkan calls at -Times seconds.
# REF: tools\run_ryujinx_rdc.ps1 (katamari-nx). qrenderdoc starts first, without the layer in its environment.
#   pwsh -File tools/rm_ryujinx_rdc.ps1 -Name dark1 -Toml out\emu_toml\dark\remember_me_nx.toml -Times "120,140" -Seconds 200
param([string]$Name = "rdc", [string]$Toml = "", [string]$Times = "120", [int]$Seconds = 200,
      [string]$Nro = "I:\x360-ports\remember-me-nx\app\out\switch-renut\renut.nro")
$root = Split-Path -Parent $PSScriptRoot
$rdc = if ($env:RENDERDOC_DIR) { $env:RENDERDOC_DIR } else { "I:\x360-ports\toolchain\RenderDoc_1.46_64" }
$out = Join-Path $root "out\rdc\$Name"
New-Item -ItemType Directory -Force $out | Out-Null
$env:RDC_OUT = $out; $env:RDC_TIMES = $Times
$q = Start-Process (Join-Path $rdc "qrenderdoc.exe") -ArgumentList "--python", "`"$(Join-Path $root 'tools\rdc_trigger.py')`"" -PassThru -WindowStyle Minimized
$env:VK_LAYER_PATH = $rdc; $env:VK_INSTANCE_LAYERS = "VK_LAYER_RENDERDOC_Capture"; $env:ENABLE_VULKAN_RENDERDOC_CAPTURE = "1"
& "I:\x360-ports\playbooks\emu-run.ps1" -Nro $Nro -Seconds $Seconds -Name $Name -Toml $Toml
Remove-Item Env:\VK_LAYER_PATH, Env:\VK_INSTANCE_LAYERS, Env:\ENABLE_VULKAN_RENDERDOC_CAPTURE
$null = $q.WaitForExit(20000)
if (-not $q.HasExited) { Stop-Process -Id $q.Id -Force }
Get-Content (Join-Path $out "trigger.txt") -ErrorAction SilentlyContinue | Select-Object -Last 8
