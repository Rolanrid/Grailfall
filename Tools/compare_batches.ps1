<#
.SYNOPSIS
    调值前后两批 auto 对局的分开统计与对比报告（不合并原始数据）。

.DESCRIPTION
    只接受受控对比的两份结果：
      * 都由 stats.ps1 正常读入（无结构错误、无无效/stuck/脏局、非 simulated）；
      * 同一 design、同一 seed 集合、同一局数、同样的席位/从者暴露；
      * toggles 与 ruleOverrides 各自在批内只有一个变体；
      * 都已是完整行（不接受旧版精简行）。
    任一条件不满足就报错退出，不会悄悄比较两个不同的批次。

    对两批各自调用 stats.ps1，输出：
      before_stats.md / after_stats.md    两份独立报告（含各自 χ²/p/CI/名次）
      before_stats.json / after_stats.json
      comparison.md                      只做描述性前后对比，不合并原始文件

.PARAMETER BeforePath
    调值前的结果 JSONL（路径相对项目根或绝对路径）。

.PARAMETER AfterPath
    调值后的结果 JSONL（必须与 BeforePath 同 design、同 seed 集合）。

.PARAMETER OutDir
    输出目录。默认 TestData\reports\compare_<时间戳>。

.PARAMETER BeforeLabel
    报告中给调值前批次用的标签，默认 before。

.PARAMETER AfterLabel
    报告中给调值后批次用的标签，默认 after。

.PARAMETER MinGames
    传给 stats.ps1；默认 300（与正式报告口径一致）。

.PARAMETER Alpha
    传给 stats.ps1；默认 0.05。

.PARAMETER Permutations
    传给 stats.ps1；默认 0（不置换）。两个批次用同一个置换种子。

.PARAMETER PermutationSeed
    传给 stats.ps1；默认 20270101。

.PARAMETER ReportTitle
    comparison.md 的一级标题；默认“调值前后对比报告（两批分别统计，不合并）”。

.PARAMETER ConditionNote
    可选。写在报告开头的“对比条件标注”，用于说明两版之间机制/条件的变化（例如任务轮换、阈值恢复）。
    即使 seed/design/暴露相同，也只能说明数据层面对齐，不代表机制完全相同。

.NOTES
    PowerShell 5.1 兼容；本文件必须保持 UTF-8 BOM。
    退出码：0 成功；2 参数/输入/可比性校验失败；3 stats.ps1 调用或输出生成失败。
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$BeforePath,
    [Parameter(Mandatory = $true)][string]$AfterPath,
    [string]$OutDir,
    [string]$BeforeLabel = 'before',
    [string]$AfterLabel = 'after',
    [int]$MinGames = 300,
    [double]$Alpha = 0.05,
    [int]$Permutations = 0,
    [int]$PermutationSeed = 20270101,
    [string]$ReportTitle = '调值前后对比报告（两批分别统计，不合并）',
    [string]$ConditionNote = ''
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$statsScript = Join-Path $PSScriptRoot 'stats.ps1'

function Resolve-ProjectPath {
    param([string]$PathText)
    if ([System.IO.Path]::IsPathRooted($PathText)) {
        return [System.IO.Path]::GetFullPath($PathText)
    }
    return [System.IO.Path]::GetFullPath((Join-Path $projectRoot $PathText))
}

function Read-JsonRecords {
    param([string]$FilePath)
    $list = New-Object 'System.Collections.Generic.List[object]'
    $raw = [System.IO.File]::ReadAllLines($FilePath, [System.Text.Encoding]::UTF8)
    $lineNo = 0
    foreach ($line in $raw) {
        $lineNo++
        if ([string]::IsNullOrWhiteSpace($line)) { continue }
        try {
            $list.Add(($line | ConvertFrom-Json))
        } catch {
            throw "JSONL 解析失败: $FilePath 第 $lineNo 行: $($_.Exception.Message)"
        }
    }
    return $list.ToArray()
}

function Get-FirstRecordField {
    param($Record, [string]$Name)
    $prop = $Record.PSObject.Properties[$Name]
    if ($null -ne $prop) { return $prop.Value }
    return $null
}

function Format-PValue {
    param([double]$P)
    if ($P -lt 0.0001) { return 'p<0.0001' }
    return ('p={0:0.0000}' -f $P)
}

function Format-Percent {
    param([double]$Rate)
    return ('{0:0.00}%' -f ($Rate * 100))
}

function Format-CI {
    param($Category)
    return ('{0}–{1}' -f (Format-Percent $Category.CiLow), (Format-Percent $Category.CiHigh))
}

function Format-DeltaPp {
    param([double]$Before, [double]$After)
    return (('{0:+0.00;-0.00;0.00}' -f (($After - $Before) * 100)) + ' pp')
}

function Format-DeltaRank {
    param([double]$Before, [double]$After)
    return ('{0:+0.000;-0.000;0.000}' -f ($After - $Before))
}

function Format-VictoryTypes {
    param($Records)
    $parts = @()
    foreach ($g in ($Records | Group-Object { $_.victory.type } | Sort-Object Name)) {
        $parts += ('{0}={1}' -f $g.Name, $g.Count)
    }
    return ($parts -join '、')
}

function Format-Rounds {
    param($Records)
    $m = $Records | Measure-Object -Property rounds -Average -Minimum -Maximum
    return ('{0:0.00} ({1}–{2})' -f $m.Average, $m.Minimum, $m.Maximum)
}

function Get-ConfigDiff {
    param($BeforeObject, $AfterObject)
    $beforeMap = @{}
    $afterMap = @{}
    if ($null -ne $BeforeObject) {
        foreach ($p in $BeforeObject.PSObject.Properties) { $beforeMap[$p.Name] = $p.Value }
    }
    if ($null -ne $AfterObject) {
        foreach ($p in $AfterObject.PSObject.Properties) { $afterMap[$p.Name] = $p.Value }
    }
    $keys = New-Object 'System.Collections.Generic.List[string]'
    foreach ($k in $beforeMap.Keys) { if (-not $keys.Contains($k)) { $keys.Add($k) } }
    foreach ($k in $afterMap.Keys) { if (-not $keys.Contains($k)) { $keys.Add($k) } }
    $keys.Sort()
    $lines = @()
    foreach ($k in $keys) {
        $hasBefore = $beforeMap.ContainsKey($k)
        $hasAfter = $afterMap.ContainsKey($k)
        if (-not $hasBefore -or -not $hasAfter) {
            $bv = if ($hasBefore) { $beforeMap[$k] | ConvertTo-Json -Compress -Depth 6 } else { '<missing>' }
            $av = if ($hasAfter) { $afterMap[$k] | ConvertTo-Json -Compress -Depth 6 } else { '<missing>' }
            $lines += ('{0}: {1} → {2}' -f $k, $bv, $av)
            continue
        }
        $bv = $beforeMap[$k] | ConvertTo-Json -Compress -Depth 6
        $av = $afterMap[$k] | ConvertTo-Json -Compress -Depth 6
        if ($bv -ne $av) { $lines += ('{0}: {1} → {2}' -f $k, $bv, $av) }
    }
    return $lines
}

function Get-AgentSets {
    param($Records)
    $sets = @{}
    foreach ($r in $Records) {
        foreach ($p in $r.players) {
            $seat = [string]$p.seat
            if (-not $sets.ContainsKey($seat)) {
                $sets[$seat] = New-Object 'System.Collections.Generic.HashSet[string]'
            }
            [void]$sets[$seat].Add([string]$p.agent)
        }
    }
    return $sets
}

function Get-CategoryMap {
    param($Dimension)
    $map = @{}
    foreach ($c in $Dimension.Categories) { $map[[string]$c.Key] = $c }
    return $map
}

function Invoke-StatsJson {
    param([string]$FilePath)
    $out = & $statsScript -Path $FilePath -Mode auto -By @('seat', 'servant') -MinGames $MinGames -Alpha $Alpha -Permutations $Permutations -PermutationSeed $PermutationSeed -Json
    $jsonText = ($out | Out-String)
    try {
        $data = $jsonText | ConvertFrom-Json
    } catch {
        throw "stats.ps1 没有返回有效 JSON（$FilePath）: $($_.Exception.Message)"
    }
    return (New-Object psobject -Property @{ JsonText = $jsonText; Data = $data })
}

try {
    $beforeAbs = Resolve-ProjectPath $BeforePath
    $afterAbs = Resolve-ProjectPath $AfterPath
    foreach ($f in @($beforeAbs, $afterAbs)) {
        if (-not (Test-Path -LiteralPath $f -PathType Leaf)) {
            Write-Output "ERROR: 找不到输入文件: $f"
            exit 2
        }
    }
    if (-not (Test-Path -LiteralPath $statsScript -PathType Leaf)) {
        Write-Output "ERROR: 找不到 stats.ps1: $statsScript"
        exit 2
    }
    if ([string]::IsNullOrWhiteSpace($OutDir)) {
        $stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
        $OutDir = Join-Path $projectRoot ('TestData\reports\compare_{0}' -f $stamp)
    }
    $outDirAbs = Resolve-ProjectPath $OutDir

    $beforeStats = Invoke-StatsJson $beforeAbs
    $afterStats = Invoke-StatsJson $afterAbs
    $before = $beforeStats.Data
    $after = $afterStats.Data
    $beforeRecords = @(Read-JsonRecords $beforeAbs)
    $afterRecords = @(Read-JsonRecords $afterAbs)

    $problems = New-Object 'System.Collections.Generic.List[string]'
    foreach ($item in @(
            (New-Object psobject -Property @{ Label = $BeforeLabel; Meta = $before.meta; Records = $beforeRecords }),
            (New-Object psobject -Property @{ Label = $AfterLabel; Meta = $after.meta; Records = $afterRecords }))) {
        $label = $item.Label
        $m = $item.Meta
        $recs = $item.Records
        if ($m.games -le 0) { $problems.Add("${label}: 没有可用对局") }
        if ($m.malformedRecords -ne 0) { $problems.Add("${label}: malformedRecords=$($m.malformedRecords)") }
        foreach ($field in @('excludedByMode', 'excludedByFilter', 'excludedInvalid', 'excludedDirty', 'stuckGames', 'simulatedGames', 'dirtyGames', 'duplicateGameIdsSkipped', 'duplicateSeedConfigCount', 'nativeCompactRecords')) {
            if ($m.$field -ne 0) { $problems.Add("${label}: $field=$($m.$field)（受控对比要求为 0）") }
        }
        if ($recs.Count -ne $m.games) { $problems.Add("${label}: JSONL 条数 $($recs.Count) ≠ stats 纳入局数 $($m.games)") }
        $designs = @($m.designs)
        $modes = @($m.modes)
        if ($designs.Count -ne 1) { $problems.Add("${label}: design 不唯一（$(($designs) -join ', ')）") }
        if ($modes.Count -ne 1 -or $modes[0] -ne 'auto') { $problems.Add("${label}: mode 不是唯一的 auto") }
        if ($m.toggleVariantCount -ne 1) { $problems.Add("${label}: toggles 在批内有 $($m.toggleVariantCount) 个变体，不是受控配置") }
        if ($m.ruleOverrideVariantCount -ne 1) { $problems.Add("${label}: ruleOverrides 在批内有 $($m.ruleOverrideVariantCount) 个变体") }
    }

    $beforeDesigns = @($before.meta.designs)
    $afterDesigns = @($after.meta.designs)
    if ($beforeDesigns.Count -eq 1 -and $afterDesigns.Count -eq 1 -and [string]$beforeDesigns[0] -ne [string]$afterDesigns[0]) {
        $problems.Add("design 不同：$($beforeDesigns[0]) → $($afterDesigns[0])")
    }
    if ($before.meta.games -ne $after.meta.games) {
        $problems.Add("局数不同：$($before.meta.games) → $($after.meta.games)")
    }

    $beforeSeeds = @($beforeRecords | ForEach-Object { [int64]$_.seed } | Sort-Object -Unique)
    $afterSeeds = @($afterRecords | ForEach-Object { [int64]$_.seed } | Sort-Object -Unique)
    $seedDiff = @(Compare-Object -ReferenceObject $beforeSeeds -DifferenceObject $afterSeeds)
    if ($seedDiff.Count -gt 0) {
        $problems.Add("seed 集合不同（差异 $($seedDiff.Count) 个）；受控对比要求同一 seed 集合")
    }

    foreach ($dimName in @('seat', 'servant')) {
        $bDim = $before.dimensions.PSObject.Properties[$dimName]
        $aDim = $after.dimensions.PSObject.Properties[$dimName]
        if ($null -eq $bDim -or $null -eq $aDim) {
            $problems.Add("stats 输出缺少维度 $dimName")
            continue
        }
        $bMap = Get-CategoryMap $bDim.Value
        $aMap = Get-CategoryMap $aDim.Value
        $allKeys = New-Object 'System.Collections.Generic.List[string]'
        foreach ($k in $bMap.Keys) { if (-not $allKeys.Contains($k)) { $allKeys.Add($k) } }
        foreach ($k in $aMap.Keys) { if (-not $allKeys.Contains($k)) { $allKeys.Add($k) } }
        foreach ($k in $allKeys) {
            if (-not $bMap.ContainsKey($k) -or -not $aMap.ContainsKey($k)) {
                $problems.Add("${dimName} 类别 $k 只在一侧存在")
                continue
            }
            if ($bMap[$k].Exposure -ne $aMap[$k].Exposure) {
                $problems.Add("${dimName} 类别 $k 的席位数不同：$($bMap[$k].Exposure) → $($aMap[$k].Exposure)")
            }
        }
    }

    if ($problems.Count -gt 0) {
        Write-Output 'ERROR: 两批不满足受控对比条件：'
        foreach ($p in $problems) { Write-Output ("  - " + $p) }
        exit 2
    }
    if (-not (Test-Path -LiteralPath $outDirAbs)) {
        $null = New-Item -ItemType Directory -Path $outDirAbs -Force
    }

    $beforeMd = Join-Path $outDirAbs 'before_stats.md'
    $afterMd = Join-Path $outDirAbs 'after_stats.md'
    $beforeJsonFile = Join-Path $outDirAbs 'before_stats.json'
    $afterJsonFile = Join-Path $outDirAbs 'after_stats.json'
    $comparisonMd = Join-Path $outDirAbs 'comparison.md'

    foreach ($job in @(
            @{ Path = $beforeAbs; Md = $beforeMd },
            @{ Path = $afterAbs; Md = $afterMd })) {
        $null = & $statsScript -Path $job.Path -Mode auto -By @('seat', 'servant') -MinGames $MinGames -Alpha $Alpha -Permutations $Permutations -PermutationSeed $PermutationSeed -OutFile $job.Md
        if (-not (Test-Path -LiteralPath $job.Md -PathType Leaf)) {
            Write-Output "ERROR: 没有生成 stats 报告: $($job.Md)"
            exit 3
        }
    }
    [System.IO.File]::WriteAllText($beforeJsonFile, $beforeStats.JsonText, (New-Object System.Text.UTF8Encoding($false)))
    [System.IO.File]::WriteAllText($afterJsonFile, $afterStats.JsonText, (New-Object System.Text.UTF8Encoding($false)))

    $beforeFirst = $beforeRecords[0]
    $afterFirst = $afterRecords[0]
    $bToggles = Get-FirstRecordField $beforeFirst 'toggles'
    $aToggles = Get-FirstRecordField $afterFirst 'toggles'
    $bOverrides = Get-FirstRecordField $beforeFirst 'ruleOverrides'
    $aOverrides = Get-FirstRecordField $afterFirst 'ruleOverrides'
    $toggleCountBefore = if ($null -ne $bToggles) { @($bToggles.PSObject.Properties).Count } else { 0 }
    $toggleCountAfter = if ($null -ne $aToggles) { @($aToggles.PSObject.Properties).Count } else { 0 }
    $toggleDiffs = @(Get-ConfigDiff $bToggles $aToggles)
    $overrideDiffs = @(Get-ConfigDiff $bOverrides $aOverrides)
    $bAgents = Get-AgentSets $beforeRecords
    $aAgents = Get-AgentSets $afterRecords

    function Get-SeatDisplay {
        param([string]$SeatKey)
        $bSet = $bAgents[$SeatKey]
        $aSet = $aAgents[$SeatKey]
        if ($null -ne $bSet -and $null -ne $aSet -and $bSet.Count -eq 1 -and $aSet.Count -eq 1) {
            $bName = @($bSet)[0]
            $aName = @($aSet)[0]
            if ($bName -eq $aName -and $bName -ne 'bot') { return ('{0} {1}' -f $SeatKey, $bName) }
        }
        return $SeatKey
    }

    $sb = New-Object System.Text.StringBuilder
    function Add-Line {
        param([string]$Text)
        $null = $sb.AppendLine($Text)
    }

    Add-Line ('# ' + $ReportTitle)
    Add-Line ''
    Add-Line ('> 由 `Tools/compare_batches.ps1` 生成；生成时间 {0}。两批分别调用 `stats.ps1`，**未合并原始文件或样本**；下表仅为描述性前后对比。' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
    Add-Line ''
    if (-not [string]::IsNullOrWhiteSpace($ConditionNote)) {
        Add-Line ('> **对比条件标注：** ' + $ConditionNote)
        Add-Line ''
    }
    Add-Line '## 受控性校验'
    Add-Line ''
    Add-Line ('- 同一 design：`{0}`；同一 seed 集合（{1} 个），局数 {2}。' -f $beforeDesigns[0], $beforeSeeds.Count, $before.meta.games)
    Add-Line '- 两批均无结构错误、无无效局、无 stuck、无脏工作区、无旧版精简行；每批 toggles/ruleOverrides 各 1 个变体；每批的席位/从者暴露相同。'
    Add-Line ('- 注意：局数 {0} 对 MinGames={1} 的统计警告仍见各自报告（本工具不改变该门槛）。' -f $before.meta.games, $MinGames)
    Add-Line ''
    Add-Line '## 批次元数据'
    Add-Line ''
    Add-Line ('| 项目 | {0} | {1} |' -f $BeforeLabel, $AfterLabel)
    Add-Line '|---|---|---|'
    Add-Line ('| 文件 | `{0}` | `{1}` |' -f (Split-Path -Leaf $beforeAbs), (Split-Path -Leaf $afterAbs))
    Add-Line ('| commit | {0} | {1} |' -f (@($before.meta.commits) -join ', '), (@($after.meta.commits) -join ', '))
    $bDirty = if ($before.meta.dirtyGames -eq 0) { 'false' } else { 'true' }
    $aDirty = if ($after.meta.dirtyGames -eq 0) { 'false' } else { 'true' }
    Add-Line ('| worktreeDirty | {0} | {1} |' -f $bDirty, $aDirty)
    Add-Line ('| build / rulesVersion | {0} / {1} | {2} / {3} |' -f (@($before.meta.builds) -join ', '), (@($before.meta.rulesVersions) -join ', '), (@($after.meta.builds) -join ', '), (@($after.meta.rulesVersions) -join ', '))
    Add-Line ('| 局数 | {0} | {1} |' -f $before.meta.games, $after.meta.games)
    Add-Line ('| 种子 | {0}..{1} | {2}..{3} |' -f $beforeSeeds[0], $beforeSeeds[$beforeSeeds.Count - 1], $afterSeeds[0], $afterSeeds[$afterSeeds.Count - 1])
    Add-Line ('| 平均回合 (min–max) | {0} | {1} |' -f (Format-Rounds $beforeRecords), (Format-Rounds $afterRecords))
    Add-Line ('| 胜利方式 | {0} | {1} |' -f (Format-VictoryTypes $beforeRecords), (Format-VictoryTypes $afterRecords))
    Add-Line ('| toggles 数量 | {0} | {1} |' -f $toggleCountBefore, $toggleCountAfter)
    Add-Line ('| ruleOverrides | `{0}` | `{1}` |' -f ($bOverrides | ConvertTo-Json -Compress -Depth 6), ($aOverrides | ConvertTo-Json -Compress -Depth 6))
    Add-Line ''
    Add-Line ('{0} 席位→agent：{1}；{2} 席位→agent：{3}。' -f $BeforeLabel, ((1..6 | ForEach-Object { $s = [string]$_; if ($bAgents.ContainsKey($s) -and $bAgents[$s].Count -eq 1) { '{0}={1}' -f $s, (@($bAgents[$s])[0]) } else { '{0}=?' -f $s } }) -join ', '), $AfterLabel, ((1..6 | ForEach-Object { $s = [string]$_; if ($aAgents.ContainsKey($s) -and $aAgents[$s].Count -eq 1) { '{0}={1}' -f $s, (@($aAgents[$s])[0]) } else { '{0}=?' -f $s } }) -join ', '))
    Add-Line ''
    Add-Line '## 整体检验（按维度）'
    Add-Line ''
    Add-Line ('| 维度 | {0} χ²(df) | {0} p | {0} V | {1} χ²(df) | {1} p | {1} V |' -f $BeforeLabel, $AfterLabel)
    Add-Line '|---|---:|---:|---:|---:|---:|---:|'
    foreach ($dimName in @('seat', 'servant')) {
        $bDim = $before.dimensions.PSObject.Properties[$dimName].Value
        $aDim = $after.dimensions.PSObject.Properties[$dimName].Value
        Add-Line ('| {0} | χ²({1})={2} | {3} | {4} | χ²({5})={6} | {7} | {8} |' -f $dimName, $bDim.WinChi2Df, $bDim.WinChi2.ToString('0.000'), (Format-PValue $bDim.WinP), $bDim.CramerV.ToString('0.000'), $aDim.WinChi2Df, $aDim.WinChi2.ToString('0.000'), (Format-PValue $aDim.WinP), $aDim.CramerV.ToString('0.000'))
    }
    Add-Line ''
    $victoryDiff = ''
    if ((Format-VictoryTypes $beforeRecords) -ne (Format-VictoryTypes $afterRecords)) { $victoryDiff = '有变化' } else { $victoryDiff = '相同' }
    Add-Line ('- 胜利方式构成：{0}。' -f $victoryDiff)
    Add-Line ('- 平均回合：{0} → {1}。' -f (Format-Rounds $beforeRecords), (Format-Rounds $afterRecords))
    Add-Line ''
    Add-Line '## 配置差异（供溯源）'
    Add-Line ''
    Add-Line ('- commit：{0} → {1}。' -f (@($before.meta.commits) -join ', '), (@($after.meta.commits) -join ', '))
    if ($toggleDiffs.Count -eq 0) { Add-Line ('- toggles：两批首条记录一致（{0} 个键）。' -f $toggleCountBefore) }
    else { Add-Line ('- toggles 变化：{0}' -f ($toggleDiffs -join '；')) }
    if ($overrideDiffs.Count -eq 0) { Add-Line '- ruleOverrides：两批首条记录一致。' }
    else { Add-Line ('- ruleOverrides 变化：{0}' -f ($overrideDiffs -join '；')) }
    Add-Line ''
    foreach ($dimName in @('seat', 'servant')) {
        $bDim = $before.dimensions.PSObject.Properties[$dimName].Value
        $aDim = $after.dimensions.PSObject.Properties[$dimName].Value
        $bMap = Get-CategoryMap $bDim
        $aMap = Get-CategoryMap $aDim
        $allKeys = New-Object 'System.Collections.Generic.List[string]'
        foreach ($k in $bMap.Keys) { if (-not $allKeys.Contains($k)) { $allKeys.Add($k) } }
        foreach ($k in $aMap.Keys) { if (-not $allKeys.Contains($k)) { $allKeys.Add($k) } }
        if ($dimName -eq 'seat') {
            $sortedKeys = @($allKeys | Sort-Object { [int]$_ })
        } else {
            $sortedKeys = @($allKeys | Sort-Object)
        }
        Add-Line ('## 按{0}' -f $(if ($dimName -eq 'seat') { '席位' } else { '从者' }))
        Add-Line ''
        Add-Line ('| 类别 | {0} 夺杯率 (夺杯/席位, 95% CI) | {1} 夺杯率 (夺杯/席位, 95% CI) | Δ夺杯率 | {0} 前四 / 均名 | {1} 前四 / 均名 |' -f $BeforeLabel, $AfterLabel)
        Add-Line '|---|---:|---:|---:|---:|---:|'
        foreach ($k in $sortedKeys) {
            $bCat = $bMap[$k]
            $aCat = $aMap[$k]
            $display = $k
            if ($dimName -eq 'seat') { $display = Get-SeatDisplay $k }
            $bRate = if ($null -ne $bCat) { '{0} ({1}/{2}, {3})' -f (Format-Percent $bCat.WinRate), $bCat.Wins, $bCat.Exposure, (Format-CI $bCat) } else { '—' }
            $aRate = if ($null -ne $aCat) { '{0} ({1}/{2}, {3})' -f (Format-Percent $aCat.WinRate), $aCat.Wins, $aCat.Exposure, (Format-CI $aCat) } else { '—' }
            $delta = if ($null -ne $bCat -and $null -ne $aCat) { Format-DeltaPp $bCat.WinRate $aCat.WinRate } else { '—' }
            $bQuality = if ($null -ne $bCat) { '{0:0.0}% / {1:0.000}' -f ($bCat.Top4Rate * 100), $bCat.MeanRank } else { '—' }
            $aQuality = if ($null -ne $aCat) { '{0:0.0}% / {1:0.000}' -f ($aCat.Top4Rate * 100), $aCat.MeanRank } else { '—' }
            Add-Line ('| {0} | {1} | {2} | {3} | {4} | {5} |' -f $display, $bRate, $aRate, $delta, $bQuality, $aQuality)
        }
        Add-Line ''
    }
    Add-Line '## 警告与限制'
    Add-Line ''
    foreach ($item in @(
            (New-Object psobject -Property @{ Label = $BeforeLabel; Meta = $before.meta }),
            (New-Object psobject -Property @{ Label = $AfterLabel; Meta = $after.meta }))) {
        $warnings = @($item.Meta.warnings)
        if ($warnings.Count -gt 0) {
            foreach ($w in $warnings) { if ($w) { Add-Line ('- {0}: {1}' -f $item.Label, $w) } }
        }
    }
    Add-Line '- 上述是描述性对比；两份 stats 报告各自给出 χ²/p/CI，不把两批合并为一个样本。跨批差异的严格统计检验（如配对检验）未包含在本工具中。'
    Add-Line '- 每局 2 份的从者维度，类别内排名 χ²(df=5) 为保守筛查；详见各自的 stats 报告。'
    Add-Line ''
    Add-Line '## 报告文件'
    Add-Line ''
    Add-Line ('- {0} 独立统计：`{1}`（JSON：`{2}`）' -f $BeforeLabel, (Split-Path -Leaf $beforeMd), (Split-Path -Leaf $beforeJsonFile))
    Add-Line ('- {0} 独立统计：`{1}`（JSON：`{2}`）' -f $AfterLabel, (Split-Path -Leaf $afterMd), (Split-Path -Leaf $afterJsonFile))
    Add-Line '- 两批分别调用 stats.ps1 的命令：'
    Add-Line ''
    Add-Line '```powershell'
    Add-Line ('powershell -NoProfile -ExecutionPolicy Bypass -File Tools\stats.ps1 -Path "{0}" -By seat,servant -MinGames {1}' -f $beforeAbs, $MinGames)
    Add-Line ('powershell -NoProfile -ExecutionPolicy Bypass -File Tools\stats.ps1 -Path "{0}" -By seat,servant -MinGames {1}' -f $afterAbs, $MinGames)
    Add-Line '```'

    [System.IO.File]::WriteAllText($comparisonMd, $sb.ToString(), (New-Object System.Text.UTF8Encoding($false)))

    Write-Output ('输出目录: {0}' -f $outDirAbs)
    Write-Output ('{0} 独立报告: {1}' -f $BeforeLabel, $beforeMd)
    Write-Output ('{0} 独立报告: {1}' -f $AfterLabel, $afterMd)
    Write-Output ('对比报告: {0}' -f $comparisonMd)
    exit 0
} catch {
    Write-Output ('ERROR: ' + $_.Exception.Message)
    exit 3
}
