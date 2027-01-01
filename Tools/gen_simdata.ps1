<#
.SYNOPSIS
    生成用于自测 Tools\stats.ps1 的“模拟对局” JSONL（不是游戏真实结果）。

.DESCRIPTION
    输出格式与 Doc\测试计划.md 的 v1 schema 相同，并带 simulated=true 标记。
    默认夹具：6 个席位、3 个从者实例（Servant_Saber / Servant_Lancer / Servant_Caster）
    各 2 份；每个 3 局块内每个席位恰好各用一次（拉丁方），暴露均衡。默认把
    Servant_Caster 的强度权重设为 1.5（可用 -StrongWeight 改，-Fair 则全为 1），
    使脚本可以演示“能检出真实偏离、且不把席位偏差误报为从者偏差”。

    本脚本只是统计脚本的测试夹具；不要把它生成的文件当作平衡结论。
    使用自带的 xorshift128（32 位，结果与 .NET 版本无关），不调用 System.Random。

.PARAMETER OutFile
    输出文件。默认 TestData\sim_results_demo.jsonl（相对项目根）。
    建议不要使用 results_*.jsonl 命名，避免混入正式统计。

.PARAMETER Games
    局数，默认 600。最好为 3 的倍数，保证席位×从者暴露完全均衡。

.PARAMETER Seed
    基准种子（每条记录：seed = (Seed + 序号 * 7919) mod 2^31，步长 7919 与 2^31 互素）。

.PARAMETER StrongWeight
    Servant_Caster 的相对强度权重，默认 1.5；其他从者为 1.0。

.PARAMETER Fair
    所有从者权重都为 1.0（用于演示零假设；与 -StrongWeight 同时给时以 -Fair 为准）。

.NOTES
    PowerShell 5.1 兼容。本文件必须保持 UTF-8 BOM，否则 Windows PowerShell 5.1
    会按本地代码页读取而解析失败。
#>
[CmdletBinding()]
param(
    [string]$OutFile,
    [int]$Games = 600,
    [long]$Seed = 20270101,
    [double]$StrongWeight = 1.5,
    [switch]$Fair
)

$ErrorActionPreference = 'Stop'
$Invariant = [System.Globalization.CultureInfo]::InvariantCulture
$ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $OutFile) { $OutFile = Join-Path $ProjectRoot 'TestData\sim_results_demo.jsonl' }
if (-not [System.IO.Path]::IsPathRooted($OutFile)) { $OutFile = Join-Path $ProjectRoot $OutFile }
if ($Games -lt 1) { throw '-Games 必须 >= 1' }
if ($Fair) { $StrongWeight = 1.0 }
if ($StrongWeight -le 0) { throw '-StrongWeight 必须 > 0' }

$Servants = @('Servant_Saber', 'Servant_Lancer', 'Servant_Caster')
$StrongServant = 'Servant_Caster'
$Design = if ($Fair) { 'sim.selftest.fair' } else { 'sim.selftest.servant-bias' }

$script:SimX = 0
$script:SimY = 0
$script:SimZ = 0
$script:SimW = 0

function Set-SimSeed {
    param([long]$S)
    # 用 32 位 LCG 把种子铺成 4 个非全零状态字；之后只用 xorshift128 输出。
    $s = $S -band 0xFFFFFFFFL
    $s = ($s * 1664525L + 1013904223L) -band 0xFFFFFFFFL
    $script:SimX = $s
    $s = ($s * 1664525L + 1013904223L) -band 0xFFFFFFFFL
    $script:SimY = $s
    $s = ($s * 1664525L + 1013904223L) -band 0xFFFFFFFFL
    $script:SimZ = $s
    $s = ($s * 1664525L + 1013904223L) -band 0xFFFFFFFFL
    $script:SimW = $s
    if ((($script:SimX -bor $script:SimY) -bor ($script:SimZ -bor $script:SimW)) -eq 0) {
        $script:SimX = 0x9E3779B9L
    }
}

function Get-SimUInt32 {
    $t = ($script:SimX -bxor (($script:SimX -shl 11) -band 0xFFFFFFFFL))
    $script:SimX = $script:SimY
    $script:SimY = $script:SimZ
    $script:SimZ = $script:SimW
    $script:SimW = (($script:SimW -bxor ($script:SimW -shr 19)) -bxor ($t -bxor ($t -shr 8))) -band 0xFFFFFFFFL
    return $script:SimW
}

function Get-SimUniform {
    return ([double](Get-SimUInt32)) / 4294967296.0
}

function Get-SimInt {
    param([int]$Min, [int]$MaxInclusive)
    $span = $MaxInclusive - $Min + 1
    $v = $Min + [int][Math]::Floor((Get-SimUniform) * $span)
    if ($v -gt $MaxInclusive) { $v = $MaxInclusive }
    if ($v -lt $Min) { $v = $Min }
    return $v
}

$toggles = [ordered]@{
    bEnableAirdrop = $true
    bEnableAirdropMonsters = $true
    bEnableAirdropCellMarking = $true
    bEnableCellDestruction = $true
    bEnableGrail = $true
    bEnableGrailPush = $true
    bEnableEvents = $true
    bEnableResourceCells = $true
    bEnableTerrainHeight = $true
    bEnableFogOfWar = $true
    bEnableMasterReveal = $true
    bEnableMasterDetection = $true
    bEnableSeizure = $true
    bRequireActiveRevealForSeizure = $true
    bEnableSpiritForm = $true
    bEnableSpiritHunt = $true
    bEnableCommandSpell = $true
    bEnableShop = $true
    bEnableServantQuests = $true
    bEnableServants = $true
    bEnableRegionBuff = $true
    bEnableRegionShare = $true
    bEnableInterest = $true
    bEnableMasterRegen = $true
    bEnableAlliance = $true
    bAllowFixedTeams = $false
    bEnableBotPlayers = $true
    bEnableHardRoundCap = $true
    bEnableAutoBattle = $true
    bEnablePvE = $true
    bEnablePvP = $true
    bDestructionOuterToGrail = $true
    bDestructionRequireGrailConnectivity = $true
    bDestructionKeepConnectedSkeleton = $true
    bSpawnCandidateAtSkeletonTip = $true
}

$baseTime = [datetimeoffset]::Parse('2027-01-01T00:00:00+08:00', $Invariant)
$lines = New-Object System.Collections.Generic.List[string]
$baseSeed = [long]($Seed % 2147483648L)
if ($baseSeed -lt 0) { $baseSeed += 2147483648L }

for ($gi = 0; $gi -lt $Games; $gi++) {
    # 每局种子按大步长展开，避免连续种子 + 低质量 LCG 在 600 局量级产生明显的相位相关。
    $gameSeed = [int64](($baseSeed + [long]$gi * 7919L) % 2147483648L)
    Set-SimSeed $gameSeed

    $grailArrival = ((Get-SimUniform) -lt 0.30)
    $victoryType = if ($grailArrival) { 'grail_arrival' } else { 'only_master_left' }
    $rounds = Get-SimInt -Min 8 -MaxInclusive 20

    # 席位 s（0..5）在本局用 servant[s + gi (mod 3)] 的从者。
    $seatServant = New-Object 'string[]' 6
    $weights = New-Object 'double[]' 6
    for ($s = 0; $s -lt 6; $s++) {
        $sv = $Servants[($s + $gi) % 3]
        $seatServant[$s] = $sv
        $weights[$s] = if ($sv -eq $StrongServant) { $StrongWeight } else { 1.0 }
    }

    # Plackett-Luce 排名：权重越高越容易拿好名次；权重全相等时是均匀随机排列。
    $remaining = New-Object System.Collections.ArrayList
    for ($s = 0; $s -lt 6; $s++) { [void]$remaining.Add($s) }
    $rankOfSeat = New-Object 'int[]' 6
    for ($rank = 1; $rank -le 6; $rank++) {
        $total = 0.0
        foreach ($s in $remaining) { $total += $weights[$s] }
        $u = (Get-SimUniform) * $total
        $cum = 0.0
        $chosen = $remaining[$remaining.Count - 1]
        foreach ($s in $remaining) {
            $cum += $weights[$s]
            if ($u -lt $cum) { $chosen = $s; break }
        }
        $rankOfSeat[$chosen] = $rank
        $remaining.Remove($chosen)
    }

    $players = @()
    $winnerSeat = $null
    for ($s = 0; $s -lt 6; $s++) {
        $rank = $rankOfSeat[$s]
        $wonCup = ($rank -eq 1)
        if ($wonCup) { $winnerSeat = $s + 1 }

        $level = Get-SimInt -Min 3 -MaxInclusive 9
        $mana = [int](Get-SimUniform * 61.0) + (6 - $rank) * 3
        if ($mana -lt 0) { $mana = 0 }
        $charm = Get-SimInt -Min 40 -MaxInclusive 80
        $spells = Get-SimInt -Min 0 -MaxInclusive 3

        $eliminatedRound = $null
        $hp = 0
        if ($wonCup) {
            $hp = Get-SimInt -Min 20 -MaxInclusive 100
        } else {
            $isEliminated = $true
            if ($grailArrival -and $rank -le 3) { $isEliminated = $false }
            if ($isEliminated) {
                $eliminatedRound = Get-SimInt -Min 1 -MaxInclusive $rounds
                $hp = 0
            } else {
                $hp = Get-SimInt -Min 10 -MaxInclusive 100
            }
        }

        $players += [pscustomobject][ordered]@{
            seat = $s + 1
            agent = 'bot'
            master = 'master.base'
            servant = $seatServant[$s]
            rank = $rank
            wonCup = $wonCup
            finalMana = [int]$mana
            finalLevel = [int]$level
            finalHp = [int]$hp
            finalCharm = [int]$charm
            commandSpellsUsed = [int]$spells
            eliminatedRound = $eliminatedRound
        }
    }

    $record = [pscustomobject][ordered]@{
        schemaVersion = 1
        gameId = ('sim-{0}-{1:D4}' -f $baseSeed, $gi)
        date = $baseTime.AddSeconds($gi).ToString('yyyy-MM-ddTHH:mm:sszzz')
        commit = 'simulated'
        worktreeDirty = $false
        build = 'simulated'
        rulesVersion = 'simulated.v0'
        design = $Design
        seed = [int64]$gameSeed
        mode = 'auto'
        toggles = $toggles
        rounds = [int]$rounds
        victory = [pscustomobject][ordered]@{
            type = $victoryType
            winnerSeat = $winnerSeat
            round = [int]$rounds
        }
        validForBalance = $true
        simulated = $true
        notes = ('脚本自测模拟数据，非游戏真实结果；强从者 {0}（权重 {1}）；每局三从者各 2 份、按席位拉丁方轮转。' -f $StrongServant, $StrongWeight)
        players = $players
    }
    $lines.Add(($record | ConvertTo-Json -Depth 10 -Compress))
}

$full = [System.IO.Path]::GetFullPath($OutFile)
$dir = [System.IO.Path]::GetDirectoryName($full)
if ($dir -and -not (Test-Path -LiteralPath $dir)) { $null = New-Item -ItemType Directory -Path $dir -Force }
$enc = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllLines($full, $lines.ToArray(), $enc)

Write-Output ("已写入模拟数据: {0}（{1} 局）" -f $full, $Games)
Write-Output ("夹具: design={0}; 强从者={1}; 权重={2}; 每局三从者各 2 份; 席位按拉丁方轮转。" -f $Design, $StrongServant, $StrongWeight)
Write-Output '注意：全部记录带 simulated=true，仅用于自测 Tools\stats.ps1，不能作为游戏平衡结论。'
Write-Output ("用法: powershell -NoProfile -ExecutionPolicy Bypass -File `"{0}`" -Path `"{1}`" -By seat,servant" -f (Join-Path $PSScriptRoot 'stats.ps1'), $full)
