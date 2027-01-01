<#
.SYNOPSIS
    批量自动对局驱动：生成 job，并通过 EngineWire 调用游戏内 HexAutoGames。

.DESCRIPTION
    HexAutoGames <Count> <Seed> / HexAutoGamesDesign <Count> <Seed> <Design> 已在 PIE 中上线
    （2027-01-01 实测；797ce4a 之后带完整 provenance）：
      * 6 个 bot 各开一局 FHexMatch，种子依次为 Seed..Seed+Count-1；
      * 每局一行 JSONL 写到 TestData\results_<stamp>-<pid>.jsonl（游戏自己挑文件名）；
      * 新行带 runId/gameId/commit/worktreeDirty/build/rulesVersion/design/35 项 toggles（a269316 起）/
        ruleOverrides/rounds/victory{type,winnerSeat,round}/players[].master 等完整字段，
        仍不写 schemaVersion；stats.ps1 会把这种“完整原生行”当完整行，只补 schemaVersion=1
        并按完整 schema 校验。旧版精简行仍会被兼容并警告。
      * Design 支持 baseline / servant-rotate / seat-mirror；后两者走 HexAutoGamesDesign：
        servant-rotate 每局三名从者各两份、逐局轮换席位；seat-mirror 每局六席全用同一从者、
        逐局轮换（db5bd14 起，真正的席位镜像）。

    本脚本先生成 job（TestData\runs\run_*.json），再调用 runner
    （默认 Tools\autoplay_runner.ps1；可用 -RunnerScript 替换）：

        Tools\autoplay_runner.ps1 -JobPath <job.json> -OutFile <results.jsonl>

    默认 runner 只做三件事：只读查 PIE → 未运行才 control_editor.play →
    console_command "HexAutoGames <Count> <SeedBase>"（fixture design 则
    "HexAutoGamesDesign <Count> <SeedBase> <Design>"）；然后把游戏刚写的
    results_*.jsonl 找到并移动到 -OutFile。它**不会** stop/close 编辑器或 PIE，
    跑完 PIE 保持原样（如果原本没开，会被打开）。

    **UE 锁：** 只有持有 UE 锁（或 lead 同意）时才可执行非 -DryRun 的运行。
    当前入口仍不接受 toggles/ruleOverrides 覆盖；runner 会拒绝这些未生效的覆盖，
    以及 baseline/servant-rotate/seat-mirror 之外的 design。
    -DryRun 只生成 job，不接触 UE。

.PARAMETER Games
    本批局数，默认 20。

.PARAMETER BaseSeed
    种子基准，0..2147483647；本批种子为 BaseSeed..BaseSeed+Games-1（游戏入口
    使用 int32，所以要求 BaseSeed+Games-1 ≤ 2147483647）。

.PARAMETER Design
    当前入口支持的 design：baseline / servant-rotate / seat-mirror。同一批只写一种；
    runner 会把后两者作为第三参数传给 HexAutoGamesDesign。seat-mirror = 每局六席同从者、
    逐局轮换；servant-rotate = 每局三从者各两份、逐局轮换席位。

.PARAMETER OutFile
    结果 JSONL。相对路径以项目根为准；必须位于 TestData 下；默认
    TestData\results_<yyyyMMdd_HHmmss>.jsonl。

.PARAMETER TogglesFile
    可选，JSON 对象文件（规则开关覆盖）。**当前 HexAutoGames 不支持覆盖开关**；
    非 -DryRun 时默认 runner 会拒绝；-DryRun 仅把意图写进 job 供以后接口用。

.PARAMETER RuleOverridesJson
    可选，JSON 对象字符串，记录非开关类规则参数覆盖；**当前入口同样不支持**。

.PARAMETER RunnerScript
    runner（PowerShell 脚本）。不指定且非 -DryRun 时默认用
    Tools\autoplay_runner.ps1（它调用 Tools\mcp.ps1 → HexAutoGames）。
    自定义 runner 也按 -JobPath / -OutFile 调用。

.PARAMETER DryRun
    只生成 job 并退出 0，不调用 runner。

.PARAMETER SkipStats
    有 runner 时默认会用 Tools\stats.ps1 校验并打印报告；加此开关跳过。

.NOTES
    PowerShell 5.1 兼容；本文件必须保持 UTF-8 BOM。
    退出码：0 成功/DryRun；2 参数或路径错误；4 找不到 runner；5 runner 失败或输出异常。
#>
[CmdletBinding()]
param(
    [int]$Games = 20,
    [long]$BaseSeed = 20270101,
    [string]$Design = 'baseline',
    [string]$OutFile,
    [string]$TogglesFile,
    [string]$RuleOverridesJson,
    [string]$RunnerScript,
    [switch]$DryRun,
    [switch]$SkipStats
)

$ErrorActionPreference = 'Stop'
$Invariant = [System.Globalization.CultureInfo]::InvariantCulture
$ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$TestDataRoot = [System.IO.Path]::GetFullPath((Join-Path $ProjectRoot 'TestData'))

function Resolve-ProjectPath {
    param([string]$P)
    if ([System.IO.Path]::IsPathRooted($P)) { return [System.IO.Path]::GetFullPath($P) }
    return [System.IO.Path]::GetFullPath((Join-Path $ProjectRoot $P))
}

function Write-Utf8NoBom {
    param([string]$FileName, [string]$Text)
    $full = [System.IO.Path]::GetFullPath($FileName)
    $dir = [System.IO.Path]::GetDirectoryName($full)
    if ($dir -and -not (Test-Path -LiteralPath $dir)) { $null = New-Item -ItemType Directory -Path $dir -Force }
    [System.IO.File]::WriteAllText($full, $Text, (New-Object System.Text.UTF8Encoding($false)))
}

if ($Games -lt 1 -or $Games -gt 1000000) { Write-Output 'ERROR: -Games 必须在 1..1000000'; exit 2 }
if ($BaseSeed -lt 0 -or $BaseSeed -gt 2147483647) { Write-Output 'ERROR: -BaseSeed 必须在 0..2147483647（游戏入口用 int32）'; exit 2 }
if (($BaseSeed + $Games - 1) -gt 2147483647) { Write-Output 'ERROR: BaseSeed+Games-1 超出 int32 上限 2147483647'; exit 2 }
if ([string]::IsNullOrWhiteSpace($Design)) { Write-Output 'ERROR: -Design 不能为空'; exit 2 }

$now = Get-Date
if (-not $OutFile) {
    $OutFile = Join-Path $ProjectRoot ('TestData\results_{0}.jsonl' -f $now.ToString('yyyyMMdd_HHmmss'))
} else {
    $OutFile = Resolve-ProjectPath $OutFile
}
if (-not $OutFile.StartsWith($TestDataRoot + [System.IO.Path]::DirectorySeparatorChar, [System.StringComparison]::OrdinalIgnoreCase)) {
    Write-Output "ERROR: 结果文件必须放在 TestData 下：$OutFile"
    exit 2
}
if (Test-Path -LiteralPath $OutFile) {
    Write-Output "ERROR: 结果文件已存在，拒绝覆盖：$OutFile"
    exit 2
}
$outDir = [System.IO.Path]::GetDirectoryName($OutFile)
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) { $null = New-Item -ItemType Directory -Path $outDir -Force }

$togglesOverride = $null
if ($TogglesFile) {
    $tf = Resolve-ProjectPath $TogglesFile
    if (-not (Test-Path -LiteralPath $tf)) { Write-Output "ERROR: 找不到 -TogglesFile: $tf"; exit 2 }
    try {
        $togglesOverride = ([System.IO.File]::ReadAllText($tf, [System.Text.Encoding]::UTF8)) | ConvertFrom-Json
    } catch {
        Write-Output "ERROR: TogglesFile 不是合法 JSON: $($_.Exception.Message)"
        exit 2
    }
    if (-not ($togglesOverride -is [System.Management.Automation.PSCustomObject])) {
        Write-Output 'ERROR: TogglesFile 顶层必须是 JSON 对象（开关名 -> bool）'
        exit 2
    }
}

$ruleOverrides = $null
if ($RuleOverridesJson) {
    try {
        $ruleOverrides = $RuleOverridesJson | ConvertFrom-Json
    } catch {
        Write-Output "ERROR: -RuleOverridesJson 不是合法 JSON: $($_.Exception.Message)"
        exit 2
    }
    if (-not ($ruleOverrides -is [System.Management.Automation.PSCustomObject])) {
        Write-Output 'ERROR: -RuleOverridesJson 顶层必须是 JSON 对象'
        exit 2
    }
}

# 与 HexAutoGames 对齐：逐局种子是连续区间 BaseSeed..BaseSeed+Games-1。
$seeds = New-Object System.Collections.Generic.List[int64]
for ($i = 0; $i -lt $Games; $i++) {
    $seeds.Add([int64]($BaseSeed + $i))
}

# 来源信息仅作 job 描述；正式结果必须由 runner/游戏在每条记录里自己写。
$commit = 'unknown'
$worktreeDirty = $true
$branch = 'unknown'
try {
    $c = @(& git -C $ProjectRoot rev-parse --short HEAD 2>$null)
    if ($LASTEXITCODE -eq 0 -and $c.Count -gt 0) { $commit = ([string]$c[0]).Trim() }
    $b = @(& git -C $ProjectRoot rev-parse --abbrev-ref HEAD 2>$null)
    if ($LASTEXITCODE -eq 0 -and $b.Count -gt 0) { $branch = ([string]$b[0]).Trim() }
    $st = @(& git -C $ProjectRoot status --porcelain 2>$null)
    $worktreeDirty = ($st.Count -gt 0)
} catch {
    Write-Output 'WARNING: 无法读取 git 来源信息；job 标记为 dirty/unknown。正式统计要求干净工作区。'
}

$jobId = 'run-{0}-{1}' -f $now.ToString('yyyyMMdd_HHmmss'), $PID
$jobPath = Join-Path $TestDataRoot ('runs\{0}.json' -f $jobId)
$job = [pscustomobject][ordered]@{
    schemaVersion = 1
    jobId = $jobId
    createdAt = $now.ToString('yyyy-MM-ddTHH:mm:sszzz')
    design = $Design
    games = $Games
    seedBase = [int]$BaseSeed
    seedRule = 'consecutive'
    seeds = @($seeds.ToArray())
    mode = 'auto'
    togglesOverride = $togglesOverride
    ruleOverrides = $ruleOverrides
    outFile = $OutFile
    projectRoot = $ProjectRoot
    provenance = [pscustomobject][ordered]@{
        commit = $commit
        branch = $branch
        worktreeDirty = [bool]$worktreeDirty
    }
    notes = '当前 HexAutoGames/HexAutoGamesDesign 支持 baseline/servant-rotate/seat-mirror；togglesOverride/ruleOverrides 仅作未来接口意图，默认 runner 会拒绝非空值。'
}
Write-Utf8NoBom -FileName $jobPath -Text ($job | ConvertTo-Json -Depth 10)

Write-Output ('已生成 job: {0}' -f $jobPath)
Write-Output ('design={0}; games={1}; seeds=[{2} .. {3}] (连续); out={4}' -f $Design, $Games, $seeds[0], $seeds[$seeds.Count - 1], $OutFile)
Write-Output ('来源: commit={0}; branch={1}; worktreeDirty={2}' -f $commit, $branch, $worktreeDirty)
if (-not $TogglesFile) {
    Write-Output '提示: 未给 -TogglesFile；job.togglesOverride=null。当前入口只按默认规则跑；结果会把实际生效的 35 项 toggles 写出来（a269316 起；旧样本为 34 项）。'
}

if ($DryRun) {
    Write-Output 'DryRun：未调用游戏内入口（不启动 UE、不发送 console_command）。'
    exit 0
}

if (-not $RunnerScript) {
    $RunnerScript = Join-Path $PSScriptRoot 'autoplay_runner.ps1'
}

$runnerFull = Resolve-ProjectPath $RunnerScript
if (-not (Test-Path -LiteralPath $runnerFull)) {
    Write-Output "ERROR: 找不到 runner: $runnerFull（需要 -RunnerScript 指向可执行脚本，或使用默认 Tools\autoplay_runner.ps1）"
    exit 4
}
Write-Output ('调用 runner: {0} -JobPath "{1}" -OutFile "{2}"' -f $runnerFull, $jobPath, $OutFile)
$runnerArgs = @{ JobPath = $jobPath; OutFile = $OutFile }
try {
    & $runnerFull @runnerArgs
    $runnerExit = $LASTEXITCODE
} catch {
    Write-Output "ERROR: runner 抛出异常: $($_.Exception.Message)"
    exit 5
}
if ($null -eq $runnerExit) { $runnerExit = 0 }
if ($runnerExit -ne 0) {
    Write-Output "ERROR: runner 退出码 $runnerExit；已保留 job 和已写出的结果。"
    exit 5
}
if (-not (Test-Path -LiteralPath $OutFile)) {
    Write-Output "ERROR: runner 返回 0，但没有生成结果文件: $OutFile"
    exit 5
}
$lineCount = @(Get-Content -Path $OutFile -Encoding UTF8 | Where-Object { -not [string]::IsNullOrWhiteSpace($_) }).Count
if ($lineCount -ne $Games) {
    Write-Output ("WARNING: 结果行数 {0} != games {1}；统计前请确认是否中断或 runner 只写了部分对局。" -f $lineCount, $Games)
}
if ($SkipStats) { exit 0 }

Write-Output '===== stats.ps1 校验/统计 ====='
& (Join-Path $PSScriptRoot 'stats.ps1') -Path $OutFile -Mode auto
if ($LASTEXITCODE -ne 0) {
    Write-Output "ERROR: stats.ps1 退出码 $LASTEXITCODE（输出校验未通过或没有可用样本）。"
    exit 5
}
exit 0
