<#
.SYNOPSIS
    通过 EngineWire MCP 调用游戏内 HexAutoGames 的 runner（PowerShell 5.1）。

.DESCRIPTION
    供 Tools\run_autogame.ps1 -RunnerScript 调用：
        Tools\autoplay_runner.ps1 -JobPath <job.json> -OutFile <results.jsonl>

    流程：
      1. 读取 job（games、seedBase、输出路径、design、覆盖项）。
      2. 调 Tools\mcp.ps1 只读查询 manage_networking.get_sessions_info：
         - 已在 PIE：不调用 play；
         - 未在 PIE：调用 control_editor.play 启动；不调用 stop/close，跑完也不关。
      3. console_command 执行 "HexAutoGames <Count> <SeedBase>"。
         游戏同步跑完后自己写 TestData\results_<时间戳>.jsonl（原生精简格式）。
      4. 在本批开始之后新增/更新的 results_*.jsonl 中，找行数=games、
         首尾 seed 与 SeedBase..SeedBase+games-1 相符的文件，移到 -OutFile。
         找不到/行数不符 → 非 0 退出，保留原生文件供排查。

    当前 HexAutoGames 的边界（2027-01-01，797ce4a 之后）：
      - HexAutoGames <Count> <Seed>：baseline；HexAutoGamesDesign <Count> <Seed> <Design>
        支持 baseline / servant-rotate / seat-mirror，后两者按席位固定从者并逐局轮转；
      - 结果已带 runId/design/toggles/commit/worktreeDirty/... 等完整 provenance；
      - 仍不接受 toggles / ruleOverrides 覆盖，结果也不会写这些覆盖值；
      - design=seat-mirror 在当前引擎里实际与 servant-rotate 使用同一从者轮转配法
        （不是六席完全同配的镜像），runner 会警告，不能把它用于“席位镜像”结论。
    所以本 runner 会拒绝：
      - job 里非空的 togglesOverride / ruleOverrides（未实际生效）；
      - 不在 baseline / servant-rotate / seat-mirror 之内的 design；
      - job 种子不是连续的旧 job。

    测试时可用 -McpScript 指向假的 MCP 脚本；正常使用不要改。

.NOTES
    必须保存为 UTF-8 BOM；PowerShell 5.1 读取无 BOM UTF-8 .ps1 会按本地代码页解析失败。
    退出码：0 成功；2 参数/job 不合法；3 MCP/PIE 失败；4 找不到完整结果或行数不符。
    注意 UE 锁：本脚本可能启动/驱动 PIE，只能在持有 UE 锁（或 lead 同意）时运行。
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$JobPath,
    [Parameter(Mandatory = $true)][string]$OutFile,
    [string]$McpScript,
    [int]$GraceSeconds = 30
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
if (-not $McpScript) { $McpScript = Join-Path $PSScriptRoot 'mcp.ps1' }
$McpScript = (Resolve-Path -LiteralPath $McpScript).Path

function Invoke-HexMcp {
    param([string]$ArgumentsJson)
    $oldEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = @(& $McpScript -ArgumentsJson $ArgumentsJson 2>&1)
    } finally {
        $ErrorActionPreference = $oldEap
    }
    $text = (($out | ForEach-Object { [string]$_ }) -join "`n").Trim()
    if (-not $text) { throw 'MCP 没有输出' }
    try {
        $obj = $text | ConvertFrom-Json -ErrorAction Stop
    } catch {
        $short = if ($text.Length -gt 300) { $text.Substring(0, 300) } else { $text }
        throw "MCP 输出无法解析为 JSON: $short"
    }
    if ($null -ne $obj.PSObject.Properties['success'] -and -not [bool]$obj.success) {
        $msg = ''
        if ($null -ne $obj.PSObject.Properties['message']) { $msg = [string]$obj.message }
        throw "MCP 操作失败: $msg"
    }
    if ($null -ne $obj.PSObject.Properties['isError'] -and [bool]$obj.isError) {
        throw 'MCP 操作返回 isError=true'
    }
    return $obj
}

if (-not (Test-Path -LiteralPath $JobPath)) { Write-Output "ERROR: 找不到 job: $JobPath"; exit 2 }
try {
    $job = Get-Content -LiteralPath $JobPath -Raw -Encoding UTF8 | ConvertFrom-Json
} catch {
    Write-Output "ERROR: job 不是合法 JSON: $($_.Exception.Message)"
    exit 2
}
foreach ($f in @('games', 'seedBase', 'outFile', 'design')) {
    if ($null -eq $job.PSObject.Properties[$f]) { Write-Output "ERROR: job 缺少字段 $f（旧 job？请用新版 run_autogame.ps1 重新生成）"; exit 2 }
}

$games = [int]$job.games
$seedBase = [int64]$job.seedBase
if ($games -lt 1 -or $games -gt 100000) { Write-Output 'ERROR: job.games 必须在 1..100000'; exit 2 }
if ($seedBase -lt 0 -or $seedBase -gt 2147483647 -or ($seedBase + $games - 1) -gt 2147483647) {
    Write-Output 'ERROR: 游戏入口使用 int32 种子，要求 0 <= seedBase 且 seedBase+games-1 <= 2147483647'
    exit 2
}

if ($null -ne $job.togglesOverride -or $null -ne $job.ruleOverrides) {
    Write-Output 'ERROR: 当前 HexAutoGames 只接受 Count/Seed，不支持 togglesOverride / ruleOverrides；这些覆盖没被应用，不能伪称已生效。请用默认规则，或先扩展游戏入口。'
    exit 2
}
$design = [string]$job.design
$designLower = $design.ToLowerInvariant()
$supportedDesigns = @('baseline', 'servant-rotate', 'seat-mirror')
if ($supportedDesigns -notcontains $designLower) {
    Write-Output "ERROR: design='$design' 不在当前入口支持列表（baseline / servant-rotate / seat-mirror）；未知 design 不能冒充夹具结果。"
    exit 2
}
$design = $designLower
if ($designLower -eq 'seat-mirror') {
    Write-Output 'WARNING: 当前 HexAutoGamesDesign 的 seat-mirror 实际使用与 servant-rotate 相同的逐席轮转配从者（每席固定不同从者），不是“六席完全一致”的席位镜像；这批数据不能用于席位镜像结论（见 Doc/测试计划.md §2.5/§0.1）。'
}

$projectRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if ($null -ne $job.PSObject.Properties['projectRoot'] -and $job.projectRoot) {
    $projectRoot = [System.IO.Path]::GetFullPath([string]$job.projectRoot)
}
if (-not [System.IO.Path]::IsPathRooted($OutFile)) { $OutFile = Join-Path $projectRoot $OutFile }
$OutFile = [System.IO.Path]::GetFullPath($OutFile)
$testDataRoot = [System.IO.Path]::GetFullPath((Join-Path $projectRoot 'TestData'))
if (-not $OutFile.StartsWith($testDataRoot + [System.IO.Path]::DirectorySeparatorChar, [System.StringComparison]::OrdinalIgnoreCase)) {
    Write-Output "ERROR: 结果文件必须位于 TestData 下: $OutFile"
    exit 2
}
if (Test-Path -LiteralPath $OutFile) { Write-Output "ERROR: 结果文件已存在，拒绝覆盖: $OutFile"; exit 2 }
if ($null -ne $job.PSObject.Properties['outFile'] -and $job.outFile) {
    $jobOut = [System.IO.Path]::GetFullPath([string]$job.outFile)
    if ($jobOut -ne $OutFile -and $jobOut -ne [System.IO.Path]::GetFullPath($OutFile)) {
        Write-Output "ERROR: -OutFile 与 job.outFile 不一致: $OutFile vs $jobOut"
        exit 2
    }
}
if ($null -ne $job.PSObject.Properties['seeds'] -and $null -ne $job.seeds) {
    $goalSeeds = @($job.seeds)
    if ($goalSeeds.Count -ne $games) { Write-Output "ERROR: job.seeds 数量 $($goalSeeds.Count) != games $games"; exit 2 }
    for ($i = 0; $i -lt $games; $i++) {
        if ([int64]$goalSeeds[$i] -ne ($seedBase + $i)) {
            Write-Output 'ERROR: job.seeds 不是从 seedBase 起的连续种子（旧 job 或已损坏）；当前 HexAutoGames 只支持连续种子。'
            exit 2
        }
    }
}

$resultsDir = Join-Path $projectRoot 'TestData'
if (-not (Test-Path -LiteralPath $resultsDir)) { $null = New-Item -ItemType Directory -Path $resultsDir -Force }
$existing = @{}
foreach ($f in @(Get-ChildItem -LiteralPath $resultsDir -Filter 'results_*.jsonl' -File -ErrorAction SilentlyContinue)) {
    $existing[$f.FullName] = $true
}

# 只读查 PIE。只允许 play（未运行时），绝不 stop/close/pause。
$sessJson = '{"operation":"execute","capability":"manage_networking.get_sessions_info","params":{}}'
$inPie = $false
try {
    $sess = Invoke-HexMcp -ArgumentsJson $sessJson
    if ($sess.PSObject.Properties['data'] -and $sess.data.sessionsInfo -and $sess.data.sessionsInfo.inPlaySession) { $inPie = $true }
} catch {
    Write-Output "ERROR: 无法读取 PIE 会话状态（UE 锁/EngineWire？）: $($_.Exception.Message)"
    exit 3
}
if (-not $inPie) {
    Write-Output 'PIE 未运行；调用 control_editor.play 启动（不会 stop/close）。'
    try {
        $play = Invoke-HexMcp -ArgumentsJson '{"operation":"execute","capability":"control_editor.play","params":{}}'
    } catch {
        Write-Output "ERROR: control_editor.play 失败: $($_.Exception.Message)"
        exit 3
    }
    for ($i = 0; $i -lt 20; $i++) {
        Start-Sleep -Milliseconds 500
        try {
            $sess = Invoke-HexMcp -ArgumentsJson $sessJson
            if ($sess.PSObject.Properties['data'] -and $sess.data.sessionsInfo -and $sess.data.sessionsInfo.inPlaySession) { $inPie = $true; break }
        } catch { }
    }
    if (-not $inPie) { Write-Output 'ERROR: 已请求 play，但 PIE 会话未就绪'; exit 3 }
    Start-Sleep -Milliseconds 500
}

$startedAt = Get-Date
if ($designLower -eq 'baseline') {
    $commandText = "HexAutoGames $games $seedBase"
} else {
    $commandText = "HexAutoGamesDesign $games $seedBase $design"
}
Write-Output ("PIE 已运行；console_command: {0}" -f $commandText)
$commandSuccess = $false
$commandError = $null
try {
    $cmdObj = Invoke-HexMcp -ArgumentsJson (@{
            operation = 'execute'
            capability = 'control_editor.console_command'
            params = @{ command = $commandText }
        } | ConvertTo-Json -Depth 6 -Compress)
    $commandSuccess = $true
} catch {
    $commandError = $_.Exception.Message
    Write-Output "WARNING: MCP/console_command 返回异常（可能等待超时，UE 侧可能仍在跑）：$commandError"
}

# 找到本批生成的结果文件：行数=games，首尾 seed 与 SeedBase..SeedBase+games-1 相符。
$found = $null
$deadline = (Get-Date).AddSeconds([Math]::Max(5, $GraceSeconds))
while ((Get-Date) -lt $deadline) {
    $candidates = @(Get-ChildItem -LiteralPath $resultsDir -Filter 'results_*.jsonl' -File -ErrorAction SilentlyContinue |
        Where-Object { (-not $existing.ContainsKey($_.FullName)) -or ($_.LastWriteTime -gt $startedAt) } |
        Sort-Object LastWriteTime -Descending)
    foreach ($cand in $candidates) {
        $lines = @(Get-Content -LiteralPath $cand.FullName -Encoding UTF8 -ErrorAction SilentlyContinue | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
        if ($lines.Count -ne $games) { continue }
        $okSeeds = $false
        $okDesign = $true
        try {
            $first = $lines[0] | ConvertFrom-Json
            $last = $lines[$lines.Count - 1] | ConvertFrom-Json
            if ([int64]$first.seed -eq $seedBase -and [int64]$last.seed -eq ($seedBase + $games - 1)) { $okSeeds = $true }
            if ($null -ne $first.PSObject.Properties['design'] -and [string]$first.design -ne $designLower) { $okDesign = $false }
        } catch { }
        if (-not ($okSeeds -and $okDesign)) { continue }
        $found = $cand
        break
    }
    if ($found) { break }
    Start-Sleep -Milliseconds 500
}
if (-not $found) {
    if ($commandSuccess) {
        Write-Output ("ERROR: console_command 已返回，但 {0} 秒内找不到行数={1}、seed 范围正确的 results_*.jsonl；原生文件若随后出现请手动查 TestData。" -f $GraceSeconds, $games)
    } else {
        Write-Output ("ERROR: 找不到完整结果文件（MCP 错误: {0}）。若 UE 仍在跑，稍后查看 TestData/results_*.jsonl。" -f $commandError)
    }
    exit 4
}

$outDir = [System.IO.Path]::GetDirectoryName($OutFile)
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) { $null = New-Item -ItemType Directory -Path $outDir -Force }
if ($found.FullName -eq $OutFile) {
    Write-Output ("已生成 {0} 局结果: {1}（游戏直接写到了目标文件名，未移动）" -f $games, $OutFile)
} else {
    if (Test-Path -LiteralPath $OutFile) { Write-Output "ERROR: 目标已存在，拒绝覆盖: $OutFile"; exit 2 }
    Move-Item -LiteralPath $found.FullName -Destination $OutFile -Force
    Write-Output ("已生成 {0} 局结果: {1}" -f $games, $OutFile)
    Write-Output ("原始结果文件 {0} 已移动到该路径；seed={1}..{2}；design={3}。" -f $found.Name, $seedBase, ($seedBase + $games - 1), $design)
}
Write-Output '下一步: 用 Tools\stats.ps1 读取结果；完整原生行按完整 schema 校验，旧版精简行才会被归一化并给出字段缺失警告。'
exit 0
