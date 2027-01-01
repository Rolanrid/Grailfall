<#
.SYNOPSIS
    批量自动对局驱动（骨架）：先把“这一批要对局什么”固化成 job.json。

.DESCRIPTION
    当前（M0）游戏代码还没有暴露自动对局入口，因此本脚本的重点是定义并生成
    job 描述文件（TestData\runs\run_*.json），包含：每局种子、设计名、要覆盖的
    规则开关、输出路径、来源 commit / 工作区是否脏。本脚本本身不启动或关闭 UE。

    lead 计划在 PlayerController 增加 HexSelftest [seed] 与 HexAutoGames [count] [seed]
    （后者：6 个 bot 自动打 count 局，每局一行 JSONL 写到 TestData/results_*.jsonl）。
    等这两个命令和输出字段定稿后，补一个 runner 脚本（约定见下），再把
    -RunnerScript 指向它即可：

        Tools\autoplay_runner.ps1 -JobPath <job.json> -OutFile <results.jsonl>

    runner 的职责：
      1. 以无界面/快速模式跑完 job.games 局；每局一个独立种子；
      2. 每局向 OutFile 追加一行 Doc\测试计划.md 定义的 JSONL；
      3. 把工作区 commit / worktreeDirty / rulesVersion / build、以及全部生效
         toggles 写进每条记录（job 里的 togglesOverride 只是覆盖值）；
      4. 全部完成才退出 0；任一对局失败或未完成 → 非 0，并保留已写记录。

    本脚本不会编造游戏结果；没有 -DryRun 且没有 -RunnerScript 时，它只写 job
    然后以退出码 4 报告“入口尚未接入”。

.PARAMETER Games
    本批局数，默认 20。

.PARAMETER BaseSeed
    种子基准，0..4294967295。

.PARAMETER SeedStride
    每局种子增量，默认 7919（与 2^32 互素）。种子 = (BaseSeed + i*SeedStride) mod 2^32。
    避免连续整数种子在弱随机数实现下产生相位相关；游戏侧仍必须用合格 PRNG。

.PARAMETER Design
    夹具名，例如 baseline / seat-mirror / servant-rotate / toggle-off-airdrop。
    同一批只写一种 design；不要跨夹具合并统计。

.PARAMETER OutFile
    结果 JSONL。相对路径以项目根为准；必须位于 TestData 下；默认
    TestData\results_<yyyyMMdd_HHmmss>.jsonl。

.PARAMETER TogglesFile
    可选，JSON 对象文件（规则开关的覆盖值）。未来由 lead/烛提供正式的
    FHexRules 默认值文件；当前不放模板，以免把“设计草案”误当作默认值。

.PARAMETER RuleOverridesJson
    可选，JSON 对象字符串，记录非开关类规则参数覆盖（例如空投间隔）。

.PARAMETER RunnerScript
    可选，未来接入的 runner（PowerShell 脚本）。给了才会真正调用游戏。
    lead 计划中的入口是控制台命令 HexAutoGames [count] [seed]；runner 定稿后
    应改为调用它（并把实际 seed / 全部生效开关 / 版本写进结果）。
    调用参数固定为 -JobPath / -OutFile；本原型没有超时/进度控制，
    等入口确定后再补（不要在 UE 被占用时调用）。

.PARAMETER DryRun
    只生成 job 并退出 0，不调用 runner。

.PARAMETER SkipStats
    有 runner 时默认会用 Tools\stats.ps1 校验并打印报告；加此开关跳过。

.NOTES
    PowerShell 5.1 兼容；本文件必须保持 UTF-8 BOM。
    退出码：0 成功/DryRun；2 参数或路径错误；4 未接入入口；5 runner 失败或输出异常。
#>
[CmdletBinding()]
param(
    [int]$Games = 20,
    [long]$BaseSeed = 20270101,
    [long]$SeedStride = 7919,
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
if ($BaseSeed -lt 0 -or $BaseSeed -gt 4294967295) { Write-Output 'ERROR: -BaseSeed 必须在 0..4294967295'; exit 2 }
if ($SeedStride -lt 1 -or $SeedStride -gt 4294967295) { Write-Output 'ERROR: -SeedStride 必须在 1..4294967295'; exit 2 }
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

# 生成不重复的 32 位种子；同一步长与 2^32 不互素时可能提前回绕，直接报错而不是静默重用。
$seeds = New-Object System.Collections.Generic.List[int64]
$seenSeeds = @{}
for ($i = 0; $i -lt $Games; $i++) {
    $s = [int64](([int64]$BaseSeed + [int64]$i * [int64]$SeedStride) % 4294967296L)
    if ($seenSeeds.ContainsKey($s)) {
        Write-Output ("ERROR: 种子回绕重复（第 {0} 局，seed={1}）；请减小 Games 或换一个与 2^32 互素的 SeedStride。" -f $i, $s)
        exit 2
    }
    $seenSeeds[$s] = $true
    $seeds.Add($s)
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
    notes = 'togglesOverride 为 null 表示使用游戏默认规则开关；结果记录必须写全部生效 toggles。'
}
Write-Utf8NoBom -FileName $jobPath -Text ($job | ConvertTo-Json -Depth 10)

Write-Output ('已生成 job: {0}' -f $jobPath)
Write-Output ('design={0}; games={1}; seeds=[{2} .. {3}] (stride {4}); out={5}' -f $Design, $Games, $seeds[0], $seeds[$seeds.Count - 1], $SeedStride, $OutFile)
Write-Output ('来源: commit={0}; branch={1}; worktreeDirty={2}' -f $commit, $branch, $worktreeDirty)
if (-not $TogglesFile) {
    Write-Output '提示: 未给 -TogglesFile；job.togglesOverride=null，runner 必须按游戏默认开关运行并把生效值写进每条结果。'
}

if ($DryRun) {
    Write-Output 'DryRun：未调用游戏内入口（不启动 UE）。'
    exit 0
}

if (-not $RunnerScript) {
    Write-Output '尚未接入游戏内自动对局入口：没有 -RunnerScript，本次没有运行任何对局。'
    Write-Output '等 lead 的 HexAutoGames [count] [seed] 定稿后，把入口封成 Tools\autoplay_runner.ps1 -JobPath <job> -OutFile <results>，再带 -RunnerScript 运行本脚本。'
    exit 4
}

$runnerFull = Resolve-ProjectPath $RunnerScript
if (-not (Test-Path -LiteralPath $runnerFull)) {
    Write-Output "ERROR: 找不到 runner: $runnerFull"
    exit 2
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
& (Join-Path $PSScriptRoot 'stats.ps1') -Path $OutFile -Mode auto -MinGames $Games
if ($LASTEXITCODE -ne 0) {
    Write-Output "ERROR: stats.ps1 退出码 $LASTEXITCODE（输出校验未通过或没有可用样本）。"
    exit 5
}
exit 0
