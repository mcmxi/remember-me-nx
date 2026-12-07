# Remember Me: one PC run of renut.exe under RenderDoc's Vulkan layer, one capture at each -Times second
# (tools/rdc_trigger.py inside qrenderdoc, as tools/run_ryujinx_rdc.ps1 does for the emulator).
#   powershell -File tools/rm_pc_rdc.ps1 -Name title -Times "31" -Seconds 60 [-User pc_user] [-Extra "..."]
param([string]$Name = "rdc", [string]$Times = "31", [int]$Seconds = 60, [string]$User = "pc_user", [string]$Extra = "")
$root = Split-Path -Parent $PSScriptRoot
$rdc = if ($env:RENDERDOC_DIR) { $env:RENDERDOC_DIR } else { "I:\x360-ports\toolchain\RenderDoc_1.46_64" }
$out = Join-Path $root "out\rdc\$Name"
New-Item -ItemType Directory -Force $out | Out-Null
$env:VK_LAYER_PATH = $rdc
$env:VK_INSTANCE_LAYERS = "VK_LAYER_RENDERDOC_Capture"
$args_ = "--log_file=$out/$Name.log --audio_mute=true --fullscreen=false --window_start_minimized=false " +
         "`"--game_data_root=I:/x360-ports/Remember Me Extracted`" --user_data_root=$root/out/$User " +
         "--renut_gpu_backend=vulkan --log_file_writer=false $Extra"
$p = Start-Process (Join-Path $root "app\out\pc\renut.exe") -ArgumentList $args_ -WorkingDirectory (Join-Path $root "app\out\pc") -PassThru
Remove-Item Env:\VK_LAYER_PATH, Env:\VK_INSTANCE_LAYERS
$env:RDC_OUT = $out
$env:RDC_TIMES = $Times
$q = Start-Process (Join-Path $rdc "qrenderdoc.exe") -ArgumentList "--python", "`"$(Join-Path $root 'tools\rdc_trigger.py')`"" -PassThru -WindowStyle Minimized
$null = $p.WaitForExit($Seconds * 1000)
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
$null = $q.WaitForExit(60000)
if (-not $q.HasExited) { Stop-Process -Id $q.Id -Force }
Get-Content (Join-Path $out "trigger.txt") -ErrorAction SilentlyContinue | Select-Object -Last 6
