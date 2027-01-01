<#
.SYNOPSIS
    HexBrawl 自动对局 JSONL 统计（原型脚本，不依赖 UE）。

.DESCRIPTION
    读取 TestData\results_*.jsonl（每行一局），校验记录，并按席位 / 从者实例 /
    御主实例输出：局数、席位数、夺杯数、夺杯率及 95% Wilson CI、前四率、平均排名、
    排名分布、排名卡方（df=5）、类别间夺杯卡方检验与 Cramér's V。

    统计口径与验收方法见 Doc\测试计划.md。重点：
      * 默认只统计 mode=auto 且 validForBalance=true 的对局；agent 流程验收局单独放。
      * 夺杯率的目标是 16.6667%（每个使用该实例的席位），排名目标均匀、平均 3.5。
      * 默认拒绝“一局内多份实例”的排名卡方结论的严格性：同局名次不独立，
        χ²(df=5) 作为保守筛查；需要严格确认时加 -Permutations（同局名次置换检验），
        或使用每局每实例仅 1 份的夹具。
      * simulated=true 的记录会被显著警告；脚本自测/示例数据不能作为平衡结论。

.PARAMETER Path
    文件路径或通配符，可多个。相对路径以项目根为准。默认 <项目根>\TestData\results_*.jsonl。

.PARAMETER Mode
    auto（默认，六名自动玩家）/ agent（六个子代理）/ all。默认 auto，避免把流程
    验收局混入平衡统计。

.PARAMETER IncludeInvalid
    包含 validForBalance=false 的记录（如超时、中止、bot 接管）。仅用于诊断。

.PARAMETER ExcludeDirty
    排除 worktreeDirty=true 的记录。正式确认建议加上。

.PARAMETER Design / Commit
    只统计 design / commit 完全等于指定值的记录，避免把不同夹具或版本混在一起。

.PARAMETER By
    分组维度：seat、servant、master。默认 seat,servant。

.PARAMETER Permutations
    同局名次置换检验的置换次数（默认 0=不做）。建议正式确认时 2000；会明显更慢。

.PARAMETER Json
    输出机器可读 JSON，不输出 Markdown 文本。

.PARAMETER OutFile
    把报告写到该文件（UTF-8 无 BOM）；同时仍在控制台输出。

.PARAMETER SelfTest
    只运行脚本内数学自检（不完全 Gamma / 卡方 p / 正态分位数 / Wilson），退出码 0/1。

.NOTES
    PowerShell 5.1 兼容。只读数据，除 -OutFile 外不写文件。
    退出码：0 成功；1 自检失败；2 找不到输入文件；3 没有可用样本。
#>
[CmdletBinding()]
param(
    [string[]]$Path,
    [ValidateSet('auto', 'agent', 'all')]
    [string]$Mode = 'auto',
    [switch]$IncludeInvalid,
    [switch]$ExcludeDirty,
    [string]$Design,
    [string]$Commit,
    [ValidateSet('seat', 'servant', 'master')]
    [string[]]$By = @('seat', 'servant'),
    [double]$Alpha = 0.05,
    [int]$MinGames = 300,
    [int]$Permutations = 0,
    [int]$PermutationSeed = 20270101,
    [switch]$Json,
    [string]$OutFile,
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Invariant = [System.Globalization.CultureInfo]::InvariantCulture

# ---------------------------------------------------------------------------
# 数学函数
# ---------------------------------------------------------------------------

function Get-LogGamma {
    param([double]$X)
    if ($X -le 0) { throw "Get-LogGamma: X must be > 0 (got $X)" }
    # Lanczos g=7, n=9
    $coef = @(
        0.99999999999980993,
        676.5203681218851,
        -1259.1392167224028,
        771.32342877765313,
        -176.61502916214059,
        12.507343278686905,
        -0.13857109526572012,
        9.9843695780195716e-6,
        1.5056327351493116e-7
    )
    if ($X -lt 0.5) {
        return [Math]::Log([Math]::PI) - [Math]::Log([Math]::Sin([Math]::PI * $X)) - (Get-LogGamma (1.0 - $X))
    }
    $xm = $X - 1.0
    $a = $coef[0]
    for ($i = 1; $i -lt $coef.Count; $i++) {
        $a += $coef[$i] / ($xm + $i)
    }
    $t = $xm + 7.5
    return 0.5 * [Math]::Log(2.0 * [Math]::PI) + ($xm + 0.5) * [Math]::Log($t) - $t + [Math]::Log($a)
}

function Get-RegularizedGammaQ {
    # Q(a,x) = 上不完全 Gamma / Gamma(a)
    param([double]$A, [double]$X)
    if ($X -le 0) { return 1.0 }
    if ($X -lt ($A + 1.0)) {
        # 级数求 P，再取 1-P
        $ap = $A
        $sum = 1.0 / $A
        $del = $sum
        for ($n = 1; $n -le 10000; $n++) {
            $ap += 1.0
            $del *= $X / $ap
            $sum += $del
            if ([Math]::Abs($del) -le [Math]::Abs($sum) * 1.0e-15) { break }
        }
        $p = $sum * [Math]::Exp(-$X + $A * [Math]::Log($X) - (Get-LogGamma $A))
        $q = 1.0 - $p
        if ($q -lt 0.0) { return 0.0 }
        if ($q -gt 1.0) { return 1.0 }
        return $q
    }
    # Lentz 连分式直接求 Q
    $b = $X + 1.0 - $A
    $c = 1.0e300
    $d = 1.0 / $b
    $h = $d
    for ($i = 1; $i -le 10000; $i++) {
        $an = -([double]$i) * ([double]$i - $A)
        $b += 2.0
        $d = $an * $d + $b
        if ([Math]::Abs($d) -lt 1.0e-300) { $d = 1.0e-300 }
        $c = $b + $an / $c
        if ([Math]::Abs($c) -lt 1.0e-300) { $c = 1.0e-300 }
        $d = 1.0 / $d
        $del = $d * $c
        $h *= $del
        if ([Math]::Abs($del - 1.0) -le 1.0e-15) { break }
    }
    $q = [Math]::Exp(-$X + $A * [Math]::Log($X) - (Get-LogGamma $A)) * $h
    if ($q -lt 0.0) { return 0.0 }
    if ($q -gt 1.0) { return 1.0 }
    return $q
}

function Get-ChiSquarePValue {
    param([double]$ChiSquare, [int]$Df)
    if ($Df -le 0) { return [double]::NaN }
    if ($ChiSquare -le 0.0) { return 1.0 }
    return Get-RegularizedGammaQ ($Df / 2.0) ($ChiSquare / 2.0)
}

function Get-NormalQuantile {
    # Acklam 反正态近似（双精度足够用于 CI）
    param([double]$P)
    if ($P -le 0.0 -or $P -ge 1.0) { throw "Get-NormalQuantile: P must be in (0,1)" }
    $a = @(-3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02, 1.383577518672690e+02, -3.066479806614716e+01, 2.506628277459239e+00)
    $b = @(-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02, 6.680131188771972e+01, -1.328068155288572e+01)
    $c = @(-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00, -2.549732539343734e+00, 4.374664141464968e+00, 2.938163982698783e+00)
    $d = @(7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00, 3.754408661907416e+00)
    $plow = 0.02425
    $phigh = 1.0 - $plow
    if ($P -lt $plow) {
        $q = [Math]::Sqrt(-2.0 * [Math]::Log($P))
        return ((((($c[0] * $q + $c[1]) * $q + $c[2]) * $q + $c[3]) * $q + $c[4]) * $q + $c[5]) / (((($d[0] * $q + $d[1]) * $q + $d[2]) * $q + $d[3]) * $q + 1.0)
    }
    if ($P -le $phigh) {
        $q = $P - 0.5
        $r = $q * $q
        return ((((($a[0] * $r + $a[1]) * $r + $a[2]) * $r + $a[3]) * $r + $a[4]) * $r + $a[5]) * $q / ((((($b[0] * $r + $b[1]) * $r + $b[2]) * $r + $b[3]) * $r + $b[4]) * $r + 1.0)
    }
    $q = [Math]::Sqrt(-2.0 * [Math]::Log(1.0 - $P))
    return -((((($c[0] * $q + $c[1]) * $q + $c[2]) * $q + $c[3]) * $q + $c[4]) * $q + $c[5]) / (((($d[0] * $q + $d[1]) * $q + $d[2]) * $q + $d[3]) * $q + 1.0)
}

function Get-WilsonInterval {
    param([double]$K, [double]$N, [double]$Z)
    if ($N -le 0) {
        return [pscustomobject]@{ Low = [double]::NaN; High = [double]::NaN }
    }
    $p = $K / $N
    $den = 1.0 + $Z * $Z / $N
    $center = ($p + $Z * $Z / (2.0 * $N)) / $den
    $half = $Z / $den * [Math]::Sqrt($p * (1.0 - $p) / $N + $Z * $Z / (4.0 * $N * $N))
    $lo = $center - $half
    $hi = $center + $half
    if ($lo -lt 0.0) { $lo = 0.0 }
    if ($hi -gt 1.0) { $hi = 1.0 }
    return [pscustomobject]@{ Low = $lo; High = $hi }
}

function Test-IsIntegerValue {
    param($Value)
    if ($null -eq $Value) { return $false }
    return ($Value -is [int] -or $Value -is [long] -or $Value -is [int16] -or $Value -is [byte] -or $Value -is [uint32] -or $Value -is [uint64])
}

# ---------------------------------------------------------------------------
# 记录校验
# ---------------------------------------------------------------------------

function Test-GameRecord {
    param($Game)
    $errors = New-Object System.Collections.Generic.List[string]
    if (-not ($Game -is [System.Management.Automation.PSCustomObject])) {
        $errors.Add('记录不是 JSON 对象')
        return [pscustomobject]@{ Valid = $false; Errors = @($errors) }
    }

    $topFields = @('schemaVersion', 'gameId', 'date', 'commit', 'worktreeDirty', 'build', 'rulesVersion',
        'design', 'seed', 'mode', 'toggles', 'rounds', 'victory', 'validForBalance', 'players')
    $missing = @()
    foreach ($f in $topFields) {
        if ($null -eq $Game.PSObject.Properties[$f]) { $missing += $f }
    }
    if ($missing.Count -gt 0) {
        $errors.Add('缺少顶层字段: ' + ($missing -join ', '))
        return [pscustomobject]@{ Valid = $false; Errors = @($errors) }
    }

    if (-not (Test-IsIntegerValue $Game.schemaVersion) -or [int]$Game.schemaVersion -ne 1) {
        $errors.Add('schemaVersion 必须为整数 1')
    }
    foreach ($f in @('gameId', 'commit', 'build', 'rulesVersion', 'design')) {
        if (-not ($Game.$f -is [string]) -or [string]::IsNullOrWhiteSpace([string]$Game.$f)) {
            $errors.Add("$f 必须是非空字符串")
        }
    }

    $dto = [datetimeoffset]::MinValue
    if (-not ([datetimeoffset]::TryParse([string]$Game.date, [ref]$dto))) {
        $errors.Add('date 必须是含时区的 ISO8601 时间')
    }

    if (-not ($Game.worktreeDirty -is [bool])) { $errors.Add('worktreeDirty 必须是 bool') }
    if (-not ($Game.validForBalance -is [bool])) { $errors.Add('validForBalance 必须是 bool') }
    if ($null -ne $Game.PSObject.Properties['simulated'] -and $null -ne $Game.simulated) {
        if (-not ($Game.simulated -is [bool])) { $errors.Add('simulated 必须是 bool（可选）') }
    }

    if (-not (Test-IsIntegerValue $Game.seed)) {
        $errors.Add('seed 必须是整数')
    } else {
        $sv = [int64]$Game.seed
        if ($sv -lt 0 -or $sv -gt 4294967295) { $errors.Add('seed 超出 0..4294967295') }
    }

    if (-not ($Game.mode -is [string]) -or @('auto', 'agent') -notcontains $Game.mode) {
        $errors.Add('mode 必须是 auto 或 agent')
    }

    if (-not ($Game.toggles -is [System.Management.Automation.PSCustomObject])) {
        $errors.Add('toggles 必须是对象')
    } elseif (@($Game.toggles.PSObject.Properties).Count -lt 1) {
        $errors.Add('toggles 不能为空；应写出全部生效的规则开关')
    }

    if ($null -ne $Game.PSObject.Properties['ruleOverrides'] -and $null -ne $Game.ruleOverrides) {
        if (-not ($Game.ruleOverrides -is [System.Management.Automation.PSCustomObject])) {
            $errors.Add('ruleOverrides 必须是对象（可选）')
        }
    }

    $rounds = 0
    if (-not (Test-IsIntegerValue $Game.rounds) -or [int]$Game.rounds -lt 1) {
        $errors.Add('rounds 必须是 >=1 的整数')
    } else {
        $rounds = [int]$Game.rounds
    }

    $victoryType = $null
    $winnerSeat = $null
    $victoryOk = $true
    if (-not ($Game.victory -is [System.Management.Automation.PSCustomObject])) {
        $errors.Add('victory 必须是对象')
        $victoryOk = $false
    } else {
        foreach ($f in @('type', 'winnerSeat', 'round')) {
            if ($null -eq $Game.victory.PSObject.Properties[$f]) {
                $errors.Add("victory.$f 缺失")
                $victoryOk = $false
            }
        }
        if ($victoryOk) {
            $victoryType = [string]$Game.victory.type
            $allowedTypes = @('only_master_left', 'grail_arrival', 'hard_round_cap', 'draw', 'timeout', 'abort', 'error', 'none')
            if ($allowedTypes -notcontains $victoryType) {
                $errors.Add('victory.type 不在允许集合: ' + ($allowedTypes -join '/'))
            }
            if ($null -ne $Game.victory.winnerSeat) {
                if (-not (Test-IsIntegerValue $Game.victory.winnerSeat) -or [int]$Game.victory.winnerSeat -lt 1 -or [int]$Game.victory.winnerSeat -gt 6) {
                    $errors.Add('victory.winnerSeat 必须是 1..6 或 null')
                } else {
                    $winnerSeat = [int]$Game.victory.winnerSeat
                }
            }
            if (-not (Test-IsIntegerValue $Game.victory.round) -or [int]$Game.victory.round -lt 1) {
                $errors.Add('victory.round 必须是 >=1 的整数')
            } elseif ($rounds -gt 0 -and [int]$Game.victory.round -gt $rounds) {
                $errors.Add('victory.round 不能大于 rounds')
            }
        }
    }

    $players = @($Game.players)
    if ($players.Count -ne 6) {
        $errors.Add("players 必须恰有 6 个席位（实际 $($players.Count)）")
    }

    $seatSeen = @{}
    $rankSeen = @{}
    $winnerSeats = New-Object System.Collections.Generic.List[int]
    $playerFields = @('seat', 'agent', 'master', 'servant', 'rank', 'wonCup', 'finalMana', 'finalLevel',
        'finalHp', 'finalCharm', 'commandSpellsUsed', 'eliminatedRound')

    for ($i = 0; $i -lt $players.Count; $i++) {
        $p = $players[$i]
        if (-not ($p -is [System.Management.Automation.PSCustomObject])) {
            $errors.Add("players[$i] 不是对象")
            continue
        }
        $pMissing = @()
        foreach ($f in $playerFields) {
            if ($null -eq $p.PSObject.Properties[$f]) { $pMissing += $f }
        }
        if ($pMissing.Count -gt 0) {
            $errors.Add("players[$i] 缺少字段: " + ($pMissing -join ', '))
            continue
        }
        $tag = "players[$i]"
        if (-not (Test-IsIntegerValue $p.seat) -or [int]$p.seat -lt 1 -or [int]$p.seat -gt 6) {
            $errors.Add("$tag.seat 必须是 1..6 的整数")
        } else {
            $seat = [int]$p.seat
            if ($seatSeen.ContainsKey($seat)) { $errors.Add("$tag.seat=$seat 重复") } else { $seatSeen[$seat] = $true }
        }
        if (-not ($p.agent -is [string]) -or [string]::IsNullOrWhiteSpace([string]$p.agent)) {
            $errors.Add("$tag.agent 必须是非空字符串")
        }
        if (-not ($p.master -is [string]) -or [string]::IsNullOrWhiteSpace([string]$p.master)) {
            $errors.Add("$tag.master 必须是非空字符串")
        }
        if ($null -ne $p.servant -and -not ($p.servant -is [string])) {
            $errors.Add("$tag.servant 必须是字符串或 null")
        }
        if (-not (Test-IsIntegerValue $p.rank) -or [int]$p.rank -lt 1 -or [int]$p.rank -gt 6) {
            $errors.Add("$tag.rank 必须是 1..6 的整数")
        } else {
            $rk = [int]$p.rank
            if ($rankSeen.ContainsKey($rk)) { $errors.Add("$tag.rank=$rk 重复") } else { $rankSeen[$rk] = $true }
        }
        if (-not ($p.wonCup -is [bool])) {
            $errors.Add("$tag.wonCup 必须是 bool")
        }

        foreach ($nf in @('finalMana', 'finalLevel', 'finalHp', 'finalCharm', 'commandSpellsUsed')) {
            if (-not (Test-IsIntegerValue $p.$nf)) { $errors.Add("$tag.$nf 必须是整数") }
        }
        if ((Test-IsIntegerValue $p.finalMana) -and [int64]$p.finalMana -lt 0) { $errors.Add("$tag.finalMana 不能为负") }
        if ((Test-IsIntegerValue $p.finalLevel) -and ([int]$p.finalLevel -lt 1 -or [int]$p.finalLevel -gt 9)) { $errors.Add("$tag.finalLevel 必须在 1..9") }
        if ((Test-IsIntegerValue $p.finalHp) -and ([int]$p.finalHp -lt 0 -or [int]$p.finalHp -gt 100)) { $errors.Add("$tag.finalHp 必须在 0..100") }
        if ((Test-IsIntegerValue $p.finalCharm) -and ([int]$p.finalCharm -lt 0 -or [int]$p.finalCharm -gt 100)) { $errors.Add("$tag.finalCharm 必须在 0..100") }
        if ((Test-IsIntegerValue $p.commandSpellsUsed) -and ([int]$p.commandSpellsUsed -lt 0 -or [int]$p.commandSpellsUsed -gt 3)) { $errors.Add("$tag.commandSpellsUsed 必须在 0..3") }

        if ($null -ne $p.eliminatedRound) {
            if (-not (Test-IsIntegerValue $p.eliminatedRound)) {
                $errors.Add("$tag.eliminatedRound 必须是整数或 null")
            } elseif ($rounds -gt 0 -and ([int]$p.eliminatedRound -lt 1 -or [int]$p.eliminatedRound -gt $rounds)) {
                $errors.Add("$tag.eliminatedRound 必须在 1..rounds 或为 null")
            }
        }

        if ($p.wonCup -is [bool] -and $p.wonCup) {
            if (Test-IsIntegerValue $p.seat) { $winnerSeats.Add([int]$p.seat) }
            if ((Test-IsIntegerValue $p.finalHp) -and [int]$p.finalHp -le 0) {
                $errors.Add("$tag 夺杯者 finalHp 必须 >0")
            }
            if ($null -ne $p.eliminatedRound) {
                $errors.Add("$tag 夺杯者 eliminatedRound 必须为 null")
            }
        }
    }

    if ($seatSeen.Count -ne 6) { $errors.Add("席位必须覆盖 1..6（实际 $($seatSeen.Count) 个不同席位）") }
    if ($rankSeen.Count -ne 6) { $errors.Add("rank 必须覆盖 1..6 且互不重复（实际 $($rankSeen.Count) 个不同名次）") }

    if ($playerFields.Count -gt 0) {
        if ($winnerSeats.Count -gt 1) {
            $errors.Add("一局只能有一个夺杯者（实际 $($winnerSeats.Count)）")
        }
        if ($victoryOk -and $victoryType) {
            $legitTypes = @('only_master_left', 'grail_arrival', 'hard_round_cap')
            if ($winnerSeats.Count -eq 1) {
                if ($legitTypes -notcontains $victoryType) {
                    $errors.Add("victory.type=$victoryType 时不应有夺杯者")
                }
                if ($null -eq $winnerSeat) {
                    $errors.Add('victory.winnerSeat 必须有值且等于夺杯者座位')
                } elseif ($winnerSeat -ne $winnerSeats[0]) {
                    $errors.Add("victory.winnerSeat=$winnerSeat 与夺杯者座位 $($winnerSeats[0]) 不一致")
                }
            } else {
                if ($legitTypes -contains $victoryType) {
                    $errors.Add("victory.type=$victoryType 但没有 wonCup=true 的玩家")
                }
                if ($null -ne $winnerSeat) {
                    $errors.Add('没有夺杯者时 victory.winnerSeat 必须为 null')
                }
            }
        }
        if ($Game.validForBalance -is [bool] -and $Game.validForBalance) {
            if ($winnerSeats.Count -ne 1) { $errors.Add('validForBalance=true 时必须恰有一个夺杯者') }
            if ($victoryType -and @('only_master_left', 'grail_arrival', 'hard_round_cap') -notcontains $victoryType) {
                $errors.Add('validForBalance=true 时 victory.type 必须是 only_master_left / grail_arrival / hard_round_cap')
            }
            if ($null -ne $Game.PSObject.Properties['botTakeoverSeats']) {
                $takeover = @($Game.botTakeoverSeats)
                if ($takeover.Count -gt 0) {
                    $errors.Add('有 bot 接管的对局不能标记 validForBalance=true')
                }
            }
        }
    }

    if ($null -ne $Game.PSObject.Properties['botTakeoverSeats']) {
        foreach ($s in @($Game.botTakeoverSeats)) {
            if (-not (Test-IsIntegerValue $s) -or [int]$s -lt 1 -or [int]$s -gt 6) {
                $errors.Add('botTakeoverSeats 元素必须是 1..6')
            }
        }
    }

    if ($null -ne $Game.PSObject.Properties['stuck']) {
        if (-not ($Game.stuck -is [bool])) {
            $errors.Add('stuck 必须是 bool（可选）')
        } elseif ($Game.stuck -and ($Game.validForBalance -is [bool]) -and $Game.validForBalance) {
            $errors.Add('stuck=true 的对局不能标记 validForBalance=true')
        }
    }

    return [pscustomobject]@{ Valid = ($errors.Count -eq 0); Errors = @($errors) }
}

# ---------------------------------------------------------------------------
# HexAutoGames 原生精简格式适配
#
# 2027-01-01 实测的原生行结构（缺少 v1 schema 的若干字段）：
#   gameId, date, seed, mode, commit, rounds, victory{type,winnerSeat},
#   validForBalance, stuck, players[{seat,agent,servant,rank,wonCup,finalMana,
#   finalLevel,finalHp,finalCharm,commandSpellsUsed,eliminatedRound}]
# 适配只做机械映射并明确标出 placeholder；不编造“干净工作区/真实开关”。
# ---------------------------------------------------------------------------

function Get-NativeProp {
    param($Obj, [string]$Name)
    if ($null -eq $Obj -or -not ($Obj -is [System.Management.Automation.PSCustomObject])) { return $null }
    $p = $Obj.PSObject.Properties[$Name]
    if ($null -eq $p) { return $null }
    return $p.Value
}

function Test-IsNativeHexAutoRecord {
    param($Game)
    if (-not ($Game -is [System.Management.Automation.PSCustomObject])) { return $false }
    if ($null -ne $Game.PSObject.Properties['schemaVersion']) { return $false }
    if ($null -eq $Game.PSObject.Properties['players']) { return $false }
    if ($null -eq $Game.PSObject.Properties['victory']) { return $false }
    if ($null -eq $Game.PSObject.Properties['seed'] -and $null -eq $Game.PSObject.Properties['gameId']) { return $false }
    return $true
}

function Test-IsFullNativeHexAutoRecord {
    # 797ce4a 之后的 HexAutoGames 行：虽仍没写 schemaVersion，但已带完整 provenance/
    # design/toggles/victory.round/players[].master，应作为完整行处理，不能算“精简格式”。
    param($Game)
    if (-not ($Game -is [System.Management.Automation.PSCustomObject])) { return $false }
    if ($null -ne $Game.PSObject.Properties['schemaVersion']) { return $false }
    foreach ($f in @('toggles', 'design', 'worktreeDirty', 'build', 'rulesVersion', 'commit', 'players', 'victory')) {
        if ($null -eq $Game.PSObject.Properties[$f]) { return $false }
    }
    return $true
}

function ConvertTo-V1FromNative {
    param($Game)
    $legitTypes = @('only_master_left', 'grail_arrival', 'hard_round_cap')
    $typeRaw = Get-NativeProp (Get-NativeProp $Game 'victory') 'type'
    $type = if ($null -ne $typeRaw) { [string]$typeRaw } else { 'none' }

    $stuck = $false
    $stuckRaw = Get-NativeProp $Game 'stuck'
    if ($stuckRaw -is [bool]) { $stuck = [bool]$stuckRaw }

    $players = @()
    $winnerCount = 0
    foreach ($p in @(Get-NativeProp $Game 'players')) {
        if (-not ($p -is [System.Management.Automation.PSCustomObject])) {
            $players += $p
            continue
        }
        $won = $false
        $wc = Get-NativeProp $p 'wonCup'
        if ($wc -is [bool]) { $won = [bool]$wc }
        if ($won) { $winnerCount++ }

        # 原生 -1（或 0）表示“未被淘汰”；v1 用 null。
        $elim = $null
        $elimRaw = Get-NativeProp $p 'eliminatedRound'
        if ($null -ne $elimRaw -and (Test-IsIntegerValue $elimRaw) -and [int]$elimRaw -ge 1) {
            $elim = [int]$elimRaw
        }

        $servant = $null
        $srvRaw = Get-NativeProp $p 'servant'
        if ($null -ne $srvRaw) {
            $srv = [string]$srvRaw
            if (-not [string]::IsNullOrWhiteSpace($srv)) { $servant = $srv }
        }

        $master = 'master.base'
        $masterRaw = Get-NativeProp $p 'master'
        if ($masterRaw -is [string] -and -not [string]::IsNullOrWhiteSpace([string]$masterRaw)) {
            $master = [string]$masterRaw
        }

        $players += [pscustomobject][ordered]@{
            seat = Get-NativeProp $p 'seat'
            agent = Get-NativeProp $p 'agent'
            master = $master
            servant = $servant
            rank = Get-NativeProp $p 'rank'
            wonCup = Get-NativeProp $p 'wonCup'
            finalMana = Get-NativeProp $p 'finalMana'
            finalLevel = Get-NativeProp $p 'finalLevel'
            finalHp = Get-NativeProp $p 'finalHp'
            finalCharm = Get-NativeProp $p 'finalCharm'
            commandSpellsUsed = Get-NativeProp $p 'commandSpellsUsed'
            eliminatedRound = $elim
        }
    }

    # 合法胜利才保留 winnerSeat；其余类型（draw/timeout/abort/error/none）置 null。
    $winnerSeat = $null
    $victory = Get-NativeProp $Game 'victory'
    $wsRaw = Get-NativeProp $victory 'winnerSeat'
    if ($null -ne $wsRaw -and (Test-IsIntegerValue $wsRaw) -and [int]$wsRaw -ge 1 -and [int]$wsRaw -le 6) {
        $winnerSeat = [int]$wsRaw
    }
    if ($legitTypes -notcontains $type) { $winnerSeat = $null }

    $roundsRaw = Get-NativeProp $Game 'rounds'
    $vRoundRaw = Get-NativeProp $victory 'round'
    $vRound = $vRoundRaw
    if ($null -eq $vRound -and (Test-IsIntegerValue $roundsRaw)) { $vRound = [int]$roundsRaw }

    # 只有游戏侧标记 true 且满足结构条件才保留 true；stuck / 无合法胜利 / 非唯一胜者会降级为 false。
    $valid = $false
    $validRaw = Get-NativeProp $Game 'validForBalance'
    if ($validRaw -is [bool] -and [bool]$validRaw) { $valid = $true }
    if ($stuck -or ($legitTypes -notcontains $type) -or ($winnerCount -ne 1)) { $valid = $false }

    $gameIdRaw = Get-NativeProp $Game 'gameId'
    if ($null -eq $gameIdRaw) { $gameIdRaw = Get-NativeProp $Game 'seed' }
    $seedRaw = Get-NativeProp $Game 'seed'
    if ($null -eq $seedRaw) { $seedRaw = Get-NativeProp $Game 'gameId' }

    $design = 'native.hexautogames'
    $designRaw = Get-NativeProp $Game 'design'
    if ($designRaw -is [string] -and -not [string]::IsNullOrWhiteSpace([string]$designRaw)) { $design = [string]$designRaw }

    $toggles = $null
    $togglesRaw = Get-NativeProp $Game 'toggles'
    if ($togglesRaw -is [System.Management.Automation.PSCustomObject] -and @($togglesRaw.PSObject.Properties).Count -gt 0) {
        $toggles = $togglesRaw
    } else {
        $toggles = [pscustomobject][ordered]@{ '_notRecorded' = $true }
    }

    $worktreeDirty = $true   # 未记录 = 不可验证，保守按 true（stats 会明确警告）
    $wdRaw = Get-NativeProp $Game 'worktreeDirty'
    if ($wdRaw -is [bool]) { $worktreeDirty = [bool]$wdRaw }

    $commit = 'unknown'
    $commitRaw = Get-NativeProp $Game 'commit'
    if ($commitRaw -is [string] -and -not [string]::IsNullOrWhiteSpace([string]$commitRaw)) { $commit = [string]$commitRaw }
    $build = 'unknown'
    $buildRaw = Get-NativeProp $Game 'build'
    if ($buildRaw -is [string] -and -not [string]::IsNullOrWhiteSpace([string]$buildRaw)) { $build = [string]$buildRaw }
    $rulesVersion = 'unknown'
    $rvRaw = Get-NativeProp $Game 'rulesVersion'
    if ($rvRaw -is [string] -and -not [string]::IsNullOrWhiteSpace([string]$rvRaw)) { $rulesVersion = [string]$rvRaw }
    $mode = 'auto'
    $modeRaw = Get-NativeProp $Game 'mode'
    if ($modeRaw -is [string] -and -not [string]::IsNullOrWhiteSpace([string]$modeRaw)) { $mode = [string]$modeRaw }

    # 先复制未知的额外字段（若将来的原生格式已加入 v1 字段，这里也会保留），再覆盖我们规范化的值。
    $norm = [ordered]@{}
    foreach ($prop in $Game.PSObject.Properties) {
        if (@('gameId', 'victory', 'players', 'seed', 'mode', 'stuck', 'validForBalance', 'worktreeDirty', 'toggles', 'design', 'commit', 'build', 'rulesVersion') -contains $prop.Name) { continue }
        $norm[$prop.Name] = $prop.Value
    }
    $norm['schemaVersion'] = 1
    $norm['gameId'] = [string]$gameIdRaw
    $norm['date'] = Get-NativeProp $Game 'date'
    $norm['commit'] = $commit
    $norm['worktreeDirty'] = $worktreeDirty
    $norm['build'] = $build
    $norm['rulesVersion'] = $rulesVersion
    $norm['design'] = $design
    $norm['seed'] = $seedRaw
    $norm['mode'] = $mode
    $norm['toggles'] = $toggles
    $norm['rounds'] = $roundsRaw
    $norm['victory'] = [pscustomobject][ordered]@{ type = $type; winnerSeat = $winnerSeat; round = $vRound }
    $norm['validForBalance'] = $valid
    $norm['stuck'] = $stuck
    $norm['players'] = $players
    $norm['sourceFormat'] = 'native-hexautogames'
    return [pscustomobject]$norm
}

# ---------------------------------------------------------------------------
# 聚合
# ---------------------------------------------------------------------------

function Get-CanonicalMapString {
    param($Map)
    if ($null -eq $Map) { return '' }
    $parts = @()
    foreach ($prop in ($Map.PSObject.Properties | Sort-Object Name)) {
        $parts += ($prop.Name + '=' + [string]$prop.Value)
    }
    return ($parts -join ';')
}

function Get-KeyLabel {
    param($Value, [string]$EmptyLabel)
    if ($null -eq $Value) { return $EmptyLabel }
    $s = ([string]$Value).Trim()
    if ($s.Length -eq 0) { return $EmptyLabel }
    return $s
}

function Get-PlayerCategoryKey {
    param($Player, [string]$Dimension)
    if ($Dimension -eq 'seat') { return [string][int]$Player.seat }
    if ($Dimension -eq 'servant') { return (Get-KeyLabel $Player.servant '（未召唤）') }
    if ($Dimension -eq 'master') { return (Get-KeyLabel $Player.master '（未定）') }
    throw "未知维度: $Dimension"
}

$script:HexLcgState = 0

function Set-HexLcgSeed {
    param([long]$Seed)
    $script:HexLcgState = [long]($Seed % 2147483648L)
    if ($script:HexLcgState -lt 0) { $script:HexLcgState += 2147483648L }
}

function Get-HexLcgUniform {
    $script:HexLcgState = [long](($script:HexLcgState * 1103515245L + 12345L) % 2147483648L)
    return ([double]$script:HexLcgState) / 2147483648.0
}

function Get-RankPermutationTest {
    # 在每一局内随机交换席位名次，检验“同局名次可在席位间交换”这一原假设。
    # 统计量 T = 各类别内 Σ_r (O - E)^2 / E，E = 席位数/6。
    param(
        [object[]]$Games,
        [object[]]$Rows,
        [int]$Permutations,
        [int]$Seed
    )
    if ($Permutations -le 0 -or $Rows.Count -lt 2 -or $Games.Count -lt 1) {
        return [pscustomobject]@{ P = $null; CategoryP = $null; Observed = $null; Permutations = 0; Seed = $Seed }
    }
    $observed = 0.0
    $kCount = $Rows.Count
    $observedByCategory = New-Object 'double[]' $kCount
    for ($i = 0; $i -lt $kCount; $i++) {
        if ($null -ne $Rows[$i].RankChi2 -and -not [double]::IsNaN([double]$Rows[$i].RankChi2)) {
            $observedByCategory[$i] = [double]$Rows[$i].RankChi2
            $observed += $observedByCategory[$i]
        }
    }
    $indexOf = @{}
    for ($i = 0; $i -lt $kCount; $i++) { $indexOf[[string]$Rows[$i].Key] = $i }
    $exposures = New-Object 'double[]' $kCount
    for ($i = 0; $i -lt $kCount; $i++) { $exposures[$i] = [double]$Rows[$i].Exposure }

    $gameData = New-Object System.Collections.ArrayList
    foreach ($g in $Games) {
        $ranks = New-Object 'int[]' 6
        $keys = New-Object 'int[]' 6
        foreach ($p in @($g.players)) {
            $pk = Get-PlayerCategoryKey -Player $p -Dimension $script:PermDimension
            $idx = [int]$p.seat - 1
            $ranks[$idx] = [int]$p.rank
            $keys[$idx] = [int]$indexOf[[string]$pk]
        }
        [void]$gameData.Add([pscustomobject]@{ Ranks = $ranks; Keys = $keys })
    }

    Set-HexLcgSeed $Seed
    $ge = 0
    $categoryExceed = New-Object 'int[]' $kCount
    for ($b = 0; $b -lt $Permutations; $b++) {
        $counts = New-Object 'int[]' ($kCount * 6)
        foreach ($gd in $gameData) {
            $r = [int[]]($gd.Ranks.Clone())
            for ($i = 5; $i -gt 0; $i--) {
                $j = [int][Math]::Floor((Get-HexLcgUniform) * ($i + 1))
                if ($j -lt 0) { $j = 0 }
                if ($j -gt $i) { $j = $i }
                $tmp = $r[$i]; $r[$i] = $r[$j]; $r[$j] = $tmp
            }
            for ($s = 0; $s -lt 6; $s++) {
                $ki = $gd.Keys[$s]
                $ri = $r[$s] - 1
                $counts[$ki * 6 + $ri]++
            }
        }
        $t = 0.0
        for ($ki = 0; $ki -lt $kCount; $ki++) {
            $e = $exposures[$ki] / 6.0
            if ($e -le 0.0) { continue }
            $ti = 0.0
            for ($ri = 0; $ri -lt 6; $ri++) {
                $o = [double]$counts[$ki * 6 + $ri]
                $ti += ($o - $e) * ($o - $e) / $e
            }
            $t += $ti
            if ($ti -ge ($observedByCategory[$ki] - 1.0e-9)) { $categoryExceed[$ki]++ }
        }
        if ($t -ge ($observed - 1.0e-9)) { $ge++ }
    }
    $p = ([double]($ge + 1)) / ([double]($Permutations + 1))
    $categoryP = @()
    for ($i = 0; $i -lt $kCount; $i++) {
        $categoryP += (([double]($categoryExceed[$i] + 1)) / ([double]($Permutations + 1)))
    }
    return [pscustomobject]@{
        P = $p
        CategoryP = $categoryP
        Observed = $observed
        Permutations = $Permutations
        Seed = $Seed
    }
}

function Get-DimensionAnalysis {
    param(
        [object[]]$Games,
        [string]$Dimension,
        [int]$Permutations,
        [int]$PermutationSeed
    )
    $cats = @{}
    foreach ($g in $Games) {
        $seenThisGame = @{}
        foreach ($p in @($g.players)) {
            $key = Get-PlayerCategoryKey -Player $p -Dimension $Dimension
            if (-not $cats.ContainsKey($key)) {
                $rankMap = @{}
                for ($r = 1; $r -le 6; $r++) { $rankMap[$r] = 0 }
                $cats[$key] = [pscustomobject]@{
                    Key = $key
                    Exposure = 0
                    GamesWith = 0
                    Wins = 0
                    Top4 = 0
                    SumRank = 0.0
                    Ranks = $rankMap
                }
            }
            $c = $cats[$key]
            if (-not $seenThisGame.ContainsKey($key)) {
                $seenThisGame[$key] = $true
                $c.GamesWith++
            }
            $c.Exposure++
            if ($p.wonCup -is [bool] -and $p.wonCup) { $c.Wins++ }
            $rank = [int]$p.rank
            if ($rank -le 4) { $c.Top4++ }
            $c.SumRank += $rank
            if ($c.Ranks.ContainsKey($rank)) { $c.Ranks[$rank]++ }
        }
    }

    if ($Dimension -eq 'seat') {
        $ordered = @($cats.Values | Sort-Object @{ Expression = { [int]$_.Key }; Ascending = $true })
    } else {
        $ordered = @($cats.Values | Sort-Object @{ Expression = { $_.Exposure }; Descending = $true }, @{ Expression = { $_.Key }; Ascending = $true })
    }

    $z = Get-NormalQuantile (1.0 - $Alpha / 2.0)
    $rows = @()
    foreach ($c in $ordered) {
        $exposure = [int]$c.Exposure
        $gamesWith = [int]$c.GamesWith
        if ($exposure -le 0) { continue }
        $avgCopies = $exposure / [double]$gamesWith
        $winRate = [double]$c.Wins / [double]$exposure
        $qHat = [double]$c.Wins / [double]$gamesWith
        $ciQ = Get-WilsonInterval -K $c.Wins -N $gamesWith -Z $z
        $ciLow = [double]$ciQ.Low / $avgCopies
        $ciHigh = [double]$ciQ.High / $avgCopies

        $rankChi2 = [double]::NaN
        $rankP = [double]::NaN
        $expected = $exposure / 6.0
        $chi = 0.0
        $rankCounts = @()
        for ($r = 1; $r -le 6; $r++) {
            $o = [double]$c.Ranks[$r]
            $rankCounts += [int]$c.Ranks[$r]
            $chi += ($o - $expected) * ($o - $expected) / $expected
        }
        $rankChi2 = $chi
        $rankP = Get-ChiSquarePValue -ChiSquare $chi -Df 5

        $rows += [pscustomobject][ordered]@{
            Key = $c.Key
            GamesWith = $gamesWith
            Exposure = $exposure
            CopiesPerGame = [Math]::Round($avgCopies, 4)
            Wins = [int]$c.Wins
            WinRate = $winRate
            CiLow = $ciLow
            CiHigh = $ciHigh
            Top4 = [int]$c.Top4
            Top4Rate = [double]$c.Top4 / [double]$exposure
            MeanRank = [double]$c.SumRank / [double]$exposure
            RankCounts = $rankCounts
            RankChi2 = $rankChi2
            RankChi2Df = 5
            RankP = $rankP
            RankPermutationP = $null
            RankChi2IsConservative = ($avgCopies -gt 1.0001)
        }
    }

    $totalExposure = 0
    $totalWins = 0
    foreach ($row in $rows) { $totalExposure += $row.Exposure; $totalWins += $row.Wins }

    $winChi2 = $null
    $winP = $null
    $winDf = 0
    $cramerV = $null
    if ($rows.Count -ge 2 -and $totalWins -gt 0 -and $totalExposure -gt 0) {
        $chi = 0.0
        foreach ($row in $rows) {
            $expectedWins = [double]$totalWins * [double]$row.Exposure / [double]$totalExposure
            $chi += ([double]$row.Wins - $expectedWins) * ([double]$row.Wins - $expectedWins) / $expectedWins
        }
        $winDf = $rows.Count - 1
        $winChi2 = $chi
        $winP = Get-ChiSquarePValue -ChiSquare $chi -Df $winDf
        $cramerV = [Math]::Sqrt($chi / ([double]$totalWins * [double]$winDf))
    }

    $script:PermDimension = $Dimension
    $perm = Get-RankPermutationTest -Games $Games -Rows $rows -Permutations $Permutations -Seed $PermutationSeed
    if ($null -ne $perm.CategoryP) {
        for ($i = 0; $i -lt $rows.Count; $i++) {
            $rows[$i].RankPermutationP = $perm.CategoryP[$i]
        }
    }

    return [pscustomobject][ordered]@{
        Name = $Dimension
        CategoryCount = $rows.Count
        TotalExposure = $totalExposure
        TotalWins = $totalWins
        Categories = $rows
        WinChi2 = $winChi2
        WinChi2Df = $winDf
        WinP = $winP
        CramerV = $cramerV
        RankPermutationP = $perm.P
        RankPermutationObserved = $perm.Observed
        RankPermutationCount = $perm.Permutations
        RankPermutationSeed = $perm.Seed
    }
}

# ---------------------------------------------------------------------------
# 输出辅助
# ---------------------------------------------------------------------------

function Format-Pct {
    param($Value)
    if ($null -eq $Value -or [double]::IsNaN([double]$Value)) { return '-' }
    return ([double]$Value * 100.0).ToString('0.00', $Invariant) + '%'
}

function Format-Decimal {
    param($Value, [string]$Format = '0.000')
    if ($null -eq $Value -or [double]::IsNaN([double]$Value)) { return '-' }
    return ([double]$Value).ToString($Format, $Invariant)
}

function Format-PValue {
    param($Value)
    if ($null -eq $Value -or [double]::IsNaN([double]$Value)) { return '-' }
    if ([double]$Value -lt 0.0001) { return '<0.0001' }
    return ([double]$Value).ToString('0.0000', $Invariant)
}

function Write-Utf8NoBom {
    param([string]$FileName, [string]$Text)
    $full = [System.IO.Path]::GetFullPath($FileName)
    $dir = [System.IO.Path]::GetDirectoryName($full)
    if ($dir -and -not (Test-Path -LiteralPath $dir)) {
        $null = New-Item -ItemType Directory -Path $dir -Force
    }
    $enc = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($full, $Text, $enc)
}

function Get-AlphaValidation {
    if ($Alpha -le 0.0 -or $Alpha -ge 1.0) { throw "-Alpha 必须在 (0,1) 之间" }
    if ($MinGames -lt 1) { throw "-MinGames 必须 >=1" }
    if ($Permutations -lt 0) { throw "-Permutations 不能为负" }
}

# ---------------------------------------------------------------------------
# 自检
# ---------------------------------------------------------------------------

if ($SelfTest) {
    $failures = 0
    $checks = 0
    function Assert-Close {
        param([string]$Name, [double]$Actual, [double]$Expected, [double]$Tolerance)
        $script:checks++
        $ok = ([Math]::Abs($Actual - $Expected) -le $Tolerance)
        if (-not $ok) {
            $script:failures++
            Write-Output ("FAIL {0}: actual={1:G17} expected={2:G17} tol={3}" -f $Name, $Actual, $Expected, $Tolerance)
        } else {
            Write-Output ("ok   {0}: {1:G10}" -f $Name, $Actual)
        }
    }
    Assert-Close 'Gamma(1/2)' (Get-LogGamma 0.5) (0.5 * [Math]::Log([Math]::PI)) 1e-12
    Assert-Close 'Gamma(5)' (Get-LogGamma 5.0) ([Math]::Log(24.0)) 1e-12
    Assert-Close 'chi2 p(3.841458820694124, df=1)' (Get-ChiSquarePValue -ChiSquare 3.841458820694124 -Df 1) 0.05 1e-5
    Assert-Close 'chi2 p(5.991464547107979, df=2)' (Get-ChiSquarePValue -ChiSquare 5.991464547107979 -Df 2) 0.05 1e-5
    Assert-Close 'chi2 p(11.070497693516351, df=5)' (Get-ChiSquarePValue -ChiSquare 11.070497693516351 -Df 5) 0.05 1e-5
    Assert-Close 'chi2 p(15.086272469388993, df=5)' (Get-ChiSquarePValue -ChiSquare 15.086272469388993 -Df 5) 0.01 1e-5
    Assert-Close 'chi2 p(37.65248413348277, df=25)' (Get-ChiSquarePValue -ChiSquare 37.65248413348277 -Df 25) 0.05 1e-5
    Assert-Close 'chi2 p(0, df=5)' (Get-ChiSquarePValue -ChiSquare 0.0 -Df 5) 1.0 0.0
    Assert-Close 'normal z(0.975)' (Get-NormalQuantile 0.975) 1.959963984540054 1e-8
    Assert-Close 'normal z(0.5)' (Get-NormalQuantile 0.5) 0.0 1e-12
    $w = Get-WilsonInterval -K 100 -N 600 -Z 1.959963984540054
    Assert-Close 'Wilson(100,600) low' $w.Low 0.138986790895042 1e-9
    Assert-Close 'Wilson(100,600) high' $w.High 0.198587676447425 1e-9
    Write-Output ("SELFTEST {0}: {1} checks, {2} failures" -f ($(if ($failures -eq 0) { 'OK' } else { 'FAILED' })), $checks, $failures)
    if ($failures -eq 0) { exit 0 } else { exit 1 }
}

# ---------------------------------------------------------------------------
# 读取与筛选
# ---------------------------------------------------------------------------

Get-AlphaValidation
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $PSBoundParameters.ContainsKey('Path')) {
    $Path = @(Join-Path $projectRoot 'TestData\results_*.jsonl')
} else {
    $resolved = @()
    foreach ($p in $Path) {
        if ([System.IO.Path]::IsPathRooted($p)) { $resolved += $p } else { $resolved += (Join-Path $projectRoot $p) }
    }
    $Path = $resolved
}

$files = @()
foreach ($pattern in $Path) {
    $found = @(Get-ChildItem -Path $pattern -File -ErrorAction SilentlyContinue)
    foreach ($f in $found) {
        if (-not ($files | Where-Object { $_.FullName -eq $f.FullName })) { $files += $f }
    }
}
$files = @($files | Sort-Object FullName)
if ($files.Count -eq 0) {
    Write-Output ("ERROR: 找不到输入文件。路径: " + ($Path -join '; ') + "；默认: TestData\results_*.jsonl")
    exit 2
}

$included = @()
$warnings = New-Object System.Collections.Generic.List[string]
$issues = New-Object System.Collections.Generic.List[string]
$seenGameIds = @{}
$counters = @{
    NonEmptyLines = 0
    Malformed = 0
    ExcludedMode = 0
    ExcludedFilter = 0
    ExcludedInvalid = 0
    ExcludedDirty = 0
    DuplicateGameIds = 0
    NativeIncluded = 0
    FullNativeIncluded = 0
    StuckIncluded = 0
}

foreach ($file in $files) {
    $lineNo = 0
    $lines = @(Get-Content -Path $file.FullName -Encoding UTF8 -ErrorAction Stop)
    foreach ($line in $lines) {
        $lineNo++
        if ([string]::IsNullOrWhiteSpace($line)) { continue }
        $counters.NonEmptyLines++
        try {
            $obj = $line | ConvertFrom-Json
        } catch {
            $counters.Malformed++
            if ($issues.Count -lt 20) { $issues.Add("$($file.Name):$lineNo JSON 解析失败: $($_.Exception.Message)") }
            continue
        }
        if (Test-IsNativeHexAutoRecord -Game $obj) {
            $wasFullNative = Test-IsFullNativeHexAutoRecord -Game $obj
            try {
                $obj = ConvertTo-V1FromNative -Game $obj
            } catch {
                $counters.Malformed++
                if ($issues.Count -lt 20) {
                    $issues.Add("$($file.Name):$lineNo 原生格式适配失败: $($_.Exception.Message)")
                }
                continue
            }
            if ($wasFullNative) { $obj.sourceFormat = 'hexautogames-full' }
        }
        $check = Test-GameRecord -Game $obj
        if (-not $check.Valid) {
            $counters.Malformed++
            if ($issues.Count -lt 20) {
                $issues.Add("$($file.Name):$lineNo 结构校验失败: " + (($check.Errors | Select-Object -First 3) -join '；'))
            }
            continue
        }
        if ($Mode -ne 'all' -and [string]$obj.mode -ne $Mode) { $counters.ExcludedMode++; continue }
        if ($Design -and [string]$obj.design -ne $Design) { $counters.ExcludedFilter++; continue }
        if ($Commit -and [string]$obj.commit -ne $Commit) { $counters.ExcludedFilter++; continue }
        if (-not $IncludeInvalid -and -not [bool]$obj.validForBalance) { $counters.ExcludedInvalid++; continue }
        if ($ExcludeDirty -and [bool]$obj.worktreeDirty) { $counters.ExcludedDirty++; continue }
        $gid = [string]$obj.gameId
        if ($seenGameIds.ContainsKey($gid)) {
            $counters.DuplicateGameIds++
            continue
        }
        $seenGameIds[$gid] = $true
        $included += $obj
        if ($null -ne $obj.PSObject.Properties['sourceFormat'] -and [string]$obj.sourceFormat -eq 'native-hexautogames') {
            $counters.NativeIncluded++
        }
        if ($null -ne $obj.PSObject.Properties['sourceFormat'] -and [string]$obj.sourceFormat -eq 'hexautogames-full') {
            $counters.FullNativeIncluded++
        }
        if ($obj.stuck -is [bool] -and $obj.stuck) { $counters.StuckIncluded++ }
    }
}

if ($included.Count -eq 0) {
    Write-Output ("没有可用样本。共 {0} 条非空记录；结构错误 {1}，模式排除 {2}，过滤排除 {3}，无效样本 {4}，脏工作区 {5}，重复 gameId {6}。" -f `
        $counters.NonEmptyLines, $counters.Malformed, $counters.ExcludedMode, $counters.ExcludedFilter,
        $counters.ExcludedInvalid, $counters.ExcludedDirty, $counters.DuplicateGameIds)
    if ($issues.Count -gt 0) { Write-Output ('示例问题: ' + ($issues -join ' | ')) }
    Write-Output '提示：正式自动局应写到 TestData\results_*.jsonl；脚本自测/示例数据请用 -Path 明确指定。'
    exit 3
}

$included = @($included)
# 元信息
$dates = @()
$commits = @{}
$rulesVersions = @{}
$builds = @{}
$designs = @{}
$modes = @{}
$toggleSignatures = @{}
$overrideSignatures = @{}
$seedConfigCounts = @{}
$victoryTypes = [ordered]@{}
$simulatedGames = 0
$dirtyGames = 0
foreach ($g in $included) {
    $dates += [datetimeoffset]::Parse([string]$g.date, $Invariant)
    $commits[[string]$g.commit] = $true
    $rulesVersions[[string]$g.rulesVersion] = $true
    $builds[[string]$g.build] = $true
    $designs[[string]$g.design] = $true
    $modes[[string]$g.mode] = $true
    if ($g.simulated -is [bool] -and $g.simulated) { $simulatedGames++ }
    if ($g.worktreeDirty) { $dirtyGames++ }
    $vt = [string]$g.victory.type
    if (-not $victoryTypes.Contains($vt)) { $victoryTypes[$vt] = 0 }
    $victoryTypes[$vt] = [int]$victoryTypes[$vt] + 1
    $togSig = Get-CanonicalMapString $g.toggles
    $toggleSignatures[$togSig] = $true
    $ovSig = ''
    if ($null -ne $g.PSObject.Properties['ruleOverrides']) { $ovSig = Get-CanonicalMapString $g.ruleOverrides }
    $overrideSignatures[$ovSig] = $true
    $seedKey = ([string]$g.commit) + '|' + ([string]$g.rulesVersion) + '|' + ([string]$g.design) + '|' + ([string]$g.mode) + '|' + ([string]$g.seed) + '|' + $togSig + '|' + $ovSig
    if (-not $seedConfigCounts.ContainsKey($seedKey)) { $seedConfigCounts[$seedKey] = 0 }
    $seedConfigCounts[$seedKey] = [int]$seedConfigCounts[$seedKey] + 1
}
$duplicateSeedConfigs = @($seedConfigCounts.Values | Where-Object { $_ -gt 1 })
$duplicateSeedGameCount = 0
foreach ($n in $duplicateSeedConfigs) { $duplicateSeedGameCount += ([int]$n - 1) }
$uniqueSeedCount = @($included | ForEach-Object { [string]$_.seed } | Sort-Object -Unique).Count

if ($simulatedGames -gt 0) {
    $warnings.Add("包含 simulated=true 的记录 $simulatedGames 局：这是模拟/示例数据，不是游戏真实结果，绝不能作为平衡结论。")
}
if ($counters.NativeIncluded -gt 0) {
    $warnings.Add("检测到 HexAutoGames 原生精简格式 $($counters.NativeIncluded) 局：缺少 schemaVersion / build / worktreeDirty / rulesVersion / design / toggles / victory.round / players[].master 等字段；已按 v1 归一（worktreeDirty 未记录时保守按 true，toggles 记为 {_notRecorded:true}，master 记 master.base，eliminatedRound -1 记 null，victory.round=rounds）。正式平衡结论前请让游戏侧按 §4 写出这些字段。")
}
if ($counters.StuckIncluded -gt 0) {
    $warnings.Add("包含 stuck=true 的记录 $($counters.StuckIncluded) 局；它们已按 validForBalance=false 处理（或本不应计入有效样本）。")
}
if ($dirtyGames -gt 0) {
    $warnings.Add("包含 worktreeDirty=true 的记录 $dirtyGames 局；正式确认请用干净工作区的数据，或加 -ExcludeDirty。")
}
if ($commits.Count -gt 1) { $warnings.Add("混入了 " + $commits.Count + " 个不同 commit；不要直接合并，请用 -Commit 过滤。") }
if ($rulesVersions.Count -gt 1) { $warnings.Add("混入了 " + $rulesVersions.Count + " 个不同 rulesVersion；不要直接合并。") }
if ($builds.Count -gt 1) { $warnings.Add("混入了 " + $builds.Count + " 个不同 build。") }
if ($designs.Count -gt 1) { $warnings.Add("混入了 " + $designs.Count + " 个不同 design（夹具）；请用 -Design 过滤。") }
if ($modes.Count -gt 1) { $warnings.Add("混入了自动局和代理局；默认 -Mode auto 只统计自动局。") }
if ($toggleSignatures.Count -gt 1) { $warnings.Add("混入了 " + $toggleSignatures.Count + " 组不同 toggles 配置；不同开关组合不能直接合并。") }
if ($overrideSignatures.Count -gt 1) { $warnings.Add("混入了 " + $overrideSignatures.Count + " 组不同 ruleOverrides；不能直接合并。") }
if ($counters.DuplicateGameIds -gt 0) { $warnings.Add("重复 gameId 被跳过 " + $counters.DuplicateGameIds + " 条。") }
if ($duplicateSeedConfigs.Count -gt 0) {
    $warnings.Add("发现 " + $duplicateSeedConfigs.Count + " 组同配置重复 seed（额外 " + $duplicateSeedGameCount + " 局）；同一 seed 不是独立样本，不能用 χ² 当独立重复。")
}
if ($included.Count -lt $MinGames) {
    $warnings.Add("总局数 " + $included.Count + " < MinGames=" + $MinGames + "；仅作脚本自检，不能下平衡结论。")
}

# 维度统计
$dims = [ordered]@{}
foreach ($d in $By) {
    $dims[$d] = Get-DimensionAnalysis -Games $included -Dimension $d -Permutations $Permutations -PermutationSeed $PermutationSeed
}
foreach ($d in $By) {
    foreach ($row in $dims[$d].Categories) {
        if ($row.RankChi2IsConservative) {
            $warnings.Add("维度 $d 的类别 '$($row.Key)' 每局份数 >1：同局名次不独立，排名 χ²(df=5) 仅作保守筛查；严格确认用 -Permutations 的逐类别置换 p 或单副本夹具。")
            break
        }
    }
}

$meta = [pscustomobject][ordered]@{
    files = @($files | ForEach-Object { $_.FullName })
    pathPatterns = @($Path)
    nonEmptyLines = $counters.NonEmptyLines
    games = $included.Count
    totalCupWinners = 0
    excludedByMode = $counters.ExcludedMode
    excludedByFilter = $counters.ExcludedFilter
    excludedInvalid = $counters.ExcludedInvalid
    excludedDirty = $counters.ExcludedDirty
    malformedRecords = $counters.Malformed
    duplicateGameIdsSkipped = $counters.DuplicateGameIds
    nativeCompactRecords = $counters.NativeIncluded
    fullNativeRecords = $counters.FullNativeIncluded
    stuckGames = $counters.StuckIncluded
    modeFilter = $Mode
    includeInvalid = [bool]$IncludeInvalid
    excludeDirty = [bool]$ExcludeDirty
    dateFrom = (($dates | Sort-Object) | Select-Object -First 1).ToString('yyyy-MM-ddTHH:mm:sszzz')
    dateTo = (($dates | Sort-Object) | Select-Object -Last 1).ToString('yyyy-MM-ddTHH:mm:sszzz')
    commits = @($commits.Keys | Sort-Object)
    rulesVersions = @($rulesVersions.Keys | Sort-Object)
    builds = @($builds.Keys | Sort-Object)
    designs = @($designs.Keys | Sort-Object)
    modes = @($modes.Keys | Sort-Object)
    toggleVariantCount = $toggleSignatures.Count
    ruleOverrideVariantCount = $overrideSignatures.Count
    simulatedGames = $simulatedGames
    dirtyGames = $dirtyGames
    seedCount = $uniqueSeedCount
    duplicateSeedConfigCount = $duplicateSeedConfigs.Count
    duplicateSeedExtraGames = $duplicateSeedGameCount
    alpha = $Alpha
    minGames = $MinGames
    permutations = $Permutations
    permutationSeed = $PermutationSeed
    by = @($By)
    simulated = ($simulatedGames -gt 0)
    warnings = @($warnings)
    issues = @($issues)
}
$totalCupWinners = 0
foreach ($g in $included) { foreach ($p in @($g.players)) { if ($p.wonCup -is [bool] -and $p.wonCup) { $totalCupWinners++ } } }
$meta.totalCupWinners = $totalCupWinners

$result = [pscustomobject][ordered]@{
    tool = 'HexBrawl Tools/stats.ps1'
    generatedAt = (Get-Date).ToString('yyyy-MM-ddTHH:mm:sszzz')
    meta = $meta
    victoryTypes = $victoryTypes
    dimensions = $dims
}

# ---------------------------------------------------------------------------
# 渲染 Markdown
# ---------------------------------------------------------------------------

function New-MarkdownReport {
    param($Result)
    $sb = New-Object System.Text.StringBuilder
    $m = $Result.meta
    [void]$sb.AppendLine('# HexBrawl 对局统计报告')
    [void]$sb.AppendLine('')
    [void]$sb.AppendLine('> 由 `Tools/stats.ps1` 生成。统计口径、样本量与验收方法见 `Doc/测试计划.md`。')
    [void]$sb.AppendLine('')
    [void]$sb.AppendLine('## 数据与版本')
    [void]$sb.AppendLine('')
    [void]$sb.AppendLine('- 文件：' + (($m.files | ForEach-Object { [System.IO.Path]::GetFileName($_) }) -join '、'))
    [void]$sb.AppendLine(('- 记录：{0} 条非空；纳入 {1} 局（filter={2}）；排除：模式 {3}、过滤 {4}、无效样本 {5}、脏工作区 {6}、结构错误 {7}、重复 gameId {8}。' -f `
        $m.nonEmptyLines, $m.games, $m.modeFilter, $m.excludedByMode, $m.excludedByFilter, $m.excludedInvalid,
        $m.excludedDirty, $m.malformedRecords, $m.duplicateGameIdsSkipped))
    [void]$sb.AppendLine(('- 时间：{0} ~ {1}' -f $m.dateFrom, $m.dateTo))
    [void]$sb.AppendLine(('- 版本：commit={0}；build={1}；rulesVersion={2}；design={3}。' -f `
        ($m.commits -join ','), ($m.builds -join ','), ($m.rulesVersions -join ','), ($m.designs -join ',')))
    [void]$sb.AppendLine(('- 可复现性：toggles 变体 {0} 组；ruleOverrides 变体 {1} 组；simulated 局 {2}；脏工作区 {3} 局；种子 {4} 个（同配置重复 {5} 组，多出 {6} 局）。' -f `
        $m.toggleVariantCount, $m.ruleOverrideVariantCount, $m.simulatedGames, $m.dirtyGames, $m.seedCount,
        $m.duplicateSeedConfigCount, $m.duplicateSeedExtraGames))
    $vt = @()
    foreach ($prop in $Result.victoryTypes.GetEnumerator()) { $vt += ($prop.Key + '=' + $prop.Value) }
    [void]$sb.AppendLine('- 胜利方式：' + (($vt | Sort-Object) -join '，'))
    [void]$sb.AppendLine(('- 参数：alpha={0}；MinGames={1}；置换次数={2}；置换种子={3}；维度={4}。' -f `
        $m.alpha, $m.minGames, $m.permutations, $m.permutationSeed, ($m.by -join ',')))
    [void]$sb.AppendLine('')
    if ($m.warnings.Count -gt 0) {
        [void]$sb.AppendLine('## 警告与提示')
        [void]$sb.AppendLine('')
        foreach ($w in $m.warnings) { [void]$sb.AppendLine('> **注意**：' + $w) }
        [void]$sb.AppendLine('')
    }
    if ($m.issues.Count -gt 0) {
        [void]$sb.AppendLine('## 结构问题（最多列 20 条）')
        [void]$sb.AppendLine('')
        foreach ($it in $m.issues) { [void]$sb.AppendLine('- ' + $it) }
        [void]$sb.AppendLine('')
    }

    [void]$sb.AppendLine('## 读法')
    [void]$sb.AppendLine('')
    [void]$sb.AppendLine('- 夺杯率 = 该类别的夺杯席位数 / 该类别席位数；目标是每个使用席位 1/6 = 16.67%。**不是**“该实例任意一份夺杯”的概率（每局 k 份时那个概率目标为 k/6）。')
    [void]$sb.AppendLine('- 局数 = 至少包含一份该类别的对局数；份/局 = 席位数 / 局数。前四率目标 66.67%，平均排名目标 3.50（1 最好）。')
    [void]$sb.AppendLine('- 夺杯率 95% CI 为 Wilson 区间：每局内同一类别至多有一人夺杯，故按“局”为独立单位、先估每局该类夺杯概率再除以份/局；份/局固定时是正确聚类口径。')
    [void]$sb.AppendLine('- 排名 χ²(df=5) 的期望为“席位数 / 6”。每局 1 份（席位维度）时严格；每局 >1 份时同局名次受约束，该 χ² 保守（实际期望 <5），只作筛查，标 †。')
    [void]$sb.AppendLine('- 若给了 `-Permutations`，表中的 p(置换) 是逐类别置换 p：每局内随机交换席位名次 B 次，统计量是该类别的排名 χ²，p=(超出次数+1)/(B+1)。它不依赖同局多份的独立性，也不依赖 χ² 分布；`-` 表示未做。')
    [void]$sb.AppendLine('- 类别间“夺杯检验”的期望按各类别席位数占比分配（∑期望 = 观测夺杯数），df=类别数−1；在每局每类份数固定、有效局且总夺杯数=局数时，等价于检验每类席位概率是否都是 1/6。')
    [void]$sb.AppendLine('')

    $titles = @{ seat = '按席位'; servant = '按从者实例'; master = '按御主实例' }
    foreach ($d in $m.by) {
        if (-not $Result.dimensions.Contains($d)) { continue }
        $dim = $Result.dimensions[$d]
        [void]$sb.AppendLine('## ' + $titles[$d])
        [void]$sb.AppendLine('')
        [void]$sb.AppendLine('| 类别 | 局数 | 席位数 | 份/局 | 夺杯 | 夺杯率 | 95% CI | 前四率 | 平均排名 | 排名χ²(df=5) | p(χ²) | p(置换) |')
        [void]$sb.AppendLine('|---|---:|---:|---:|---:|---:|---|---:|---:|---:|---:|---:|')
        foreach ($row in $dim.Categories) {
            $label = ([string]$row.Key).Replace('|', '\|')
            if ($row.Exposure -lt $m.minGames) { $label += ' *' }
            $chiText = (Format-Decimal $row.RankChi2 '0.000')
            if ($row.RankChi2IsConservative) { $chiText += ' †' }
            $permPText = Format-PValue $row.RankPermutationP
            [void]$sb.AppendLine(('| {0} | {1} | {2} | {3} | {4} | {5} | {6}, {7} | {8} | {9} | {10} | {11} | {12} |' -f `
                $label, $row.GamesWith, $row.Exposure, (Format-Decimal $row.CopiesPerGame '0.00'), $row.Wins,
                (Format-Pct $row.WinRate), (Format-Pct $row.CiLow), (Format-Pct $row.CiHigh),
                (Format-Pct $row.Top4Rate), (Format-Decimal $row.MeanRank '0.000'), $chiText, (Format-PValue $row.RankP), $permPText))
        }
        [void]$sb.AppendLine('')
        if ($null -ne $dim.WinChi2 -and -not [double]::IsNaN([double]$dim.WinChi2)) {
            [void]$sb.AppendLine(('- 类别间夺杯检验：χ²(df={0}) = {1}，p = {2}，Cramér''s V = {3}（观测夺杯 {4}，席位数 {5}）。' -f `
                $dim.WinChi2Df, (Format-Decimal $dim.WinChi2 '0.000'), (Format-PValue $dim.WinP),
                (Format-Decimal $dim.CramerV '0.000'), $dim.TotalWins, $dim.TotalExposure))
        } else {
            [void]$sb.AppendLine('- 类别间夺杯检验：类别不足 2 个或没有夺杯样本，跳过。')
        }
        if ($m.permutations -gt 0) {
            if ($null -ne $dim.RankPermutationP) {
                [void]$sb.AppendLine(('- 排名置换检验（同局内交换席位名次）：观测 T = {0}，p = {1}（B={2}，种子={3}）。' -f `
                    (Format-Decimal $dim.RankPermutationObserved '0.000'), (Format-PValue $dim.RankPermutationP),
                    $dim.RankPermutationCount, $dim.RankPermutationSeed))
            } else {
                [void]$sb.AppendLine('- 排名置换检验：类别不足 2 个，跳过。')
            }
        }
        [void]$sb.AppendLine('')
        [void]$sb.AppendLine('排名分布：')
        [void]$sb.AppendLine('')
        [void]$sb.AppendLine('| 类别 | 第1名 | 第2名 | 第3名 | 第4名 | 第5名 | 第6名 |')
        [void]$sb.AppendLine('|---|---:|---:|---:|---:|---:|---:|')
        foreach ($row in $dim.Categories) {
            $label = ([string]$row.Key).Replace('|', '\|')
            if ($row.Exposure -lt $m.minGames) { $label += ' *' }
            [void]$sb.AppendLine(('| {0} | {1} | {2} | {3} | {4} | {5} | {6} |' -f `
                $label, $row.RankCounts[0], $row.RankCounts[1], $row.RankCounts[2], $row.RankCounts[3], $row.RankCounts[4], $row.RankCounts[5]))
        }
        [void]$sb.AppendLine('')
        [void]$sb.AppendLine('- `*` 席位数 < MinGames，仅作描述，不能下结论。')
        [void]$sb.AppendLine('- `†` 同局多份，排名 χ² 为保守筛查（见“读法”）。')
        [void]$sb.AppendLine('')
    }
    [void]$sb.AppendLine('## 判读提示')
    [void]$sb.AppendLine('')
    [void]$sb.AppendLine('- 本报告给出的是描述统计与逐项 p 值，不代替预先指定的验收规则；多重检验请按 `Doc/测试计划.md` §5 做校正。')
    [void]$sb.AppendLine('- 这里不自动宣布“平衡”。需要：有效且独立的种子、每局份数固定、足够局数（建议筛查 ≥300 局/席位、确认 ≥1500 局/席位）；并且不把模拟数据当作真实结果。')
    [void]$sb.AppendLine('- 一局一个独立样本；同配置重复 seed 只是同一局，不能增加样本量。')
    [void]$sb.AppendLine('')
    return $sb.ToString()
}

if ($Json) {
    $out = $result | ConvertTo-Json -Depth 14
} else {
    $out = New-MarkdownReport -Result $result
}

if ($OutFile) {
    Write-Utf8NoBom -FileName $OutFile -Text $out
}
Write-Output $out
exit 0
