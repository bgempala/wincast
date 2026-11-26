# Runs the AI scenario benchmark (tests\ai_bench.cpp) for one Ollama model, in a scratch folder so the installed
# Wincast config is never touched. Saves results\<model>.json + .txt next to the project, unloads the model afterwards.
#   .\tests\live\run_bench.ps1 -Model gemma4:e4b [-Ctx 4096] [-Cat write,chat]
param([Parameter(Mandatory)][string]$Model, [int]$Ctx = 4096, [string]$Cat = '', [switch]$Detail)
$ErrorActionPreference = 'Continue'   # ollama prints its spinner on stderr, which 'Stop' would treat as a failure
$proj = Split-Path (Split-Path $PSScriptRoot)
$safe = $Model -replace '[^a-zA-Z0-9.]', '_'
$work = Join-Path $env:TEMP "wincast_bench_$safe"
$results = Join-Path $proj 'tests\results'
New-Item -ItemType Directory -Force $work, $results | Out-Null
Copy-Item (Join-Path $proj 'build\Release\wincast_bench.exe') $work -Force
'{"ollama_autostart":false,"ollama_num_ctx":' + $Ctx + ',"ollama_keep_alive_minutes":10}' | Set-Content (Join-Path $work 'config.json') -Encoding ascii

# start from a clean GPU so the cold-load time and memory numbers mean something
ollama ps | Select-Object -Skip 1 | ForEach-Object { ($_ -split '\s+')[0] } | Where-Object { $_ } | ForEach-Object { ollama stop $_ | Out-Null }
Start-Sleep 2
$vram0 = [int](nvidia-smi --query-gpu=memory.used --format=csv,noheader,nounits)

$args = @((Join-Path $proj 'tests\ai_bench_cases.json'), (Join-Path $proj 'tests\ai_eval_cases.json'), '--model', $Model, '--ctx', $Ctx, '--out', (Join-Path $results "$safe.json"))
if ($Cat) { $args += @('--cat', $Cat) }
if ($Detail) { $args += '--verbose' }
Push-Location $work
& .\wincast_bench.exe @args | Tee-Object (Join-Path $results "$safe.txt")
Pop-Location

$vram1 = [int](nvidia-smi --query-gpu=memory.used --format=csv,noheader,nounits)
$ps = (ollama ps | Select-Object -Skip 1) -join ' '
"GPU memory used by the model after the run: $($vram1 - $vram0) MB   ($ps)" | Tee-Object (Join-Path $results "$safe.txt") -Append
ollama stop $Model | Out-Null
