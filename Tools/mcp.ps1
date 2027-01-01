param(
  [Parameter(Mandatory=$true)][string]$ArgumentsJson,
  [switch]$Raw
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$base = 'http://127.0.0.1:3000/mcp'
$tokenPath = 'E:\UE5_project\HexBrawl\Saved\MCP\capability-token'
$token = (Get-Content $tokenPath -Raw).Trim()
$h = @{
  'X-MCP-Capability-Token' = $token
  'Accept' = 'application/json, text/event-stream'
}

function Extract-Json($resp) {
  $ct = "$($resp.Headers['Content-Type'])"
  $body = $resp.Content
  if ($ct -match 'text/event-stream') {
    $datas = @()
    foreach ($line in ($body -split "`n")) {
      if ($line.StartsWith('data:')) { $datas += $line.Substring(5).Trim() }
    }
    $body = ($datas -join "`n")
  }
  return $body
}

$init = '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"hexbrawl-shell","version":"1.0"}}}'
$sid = $null
try {
  $r = Invoke-WebRequest -Uri $base -Method Post -Headers $h -ContentType 'application/json' -Body $init -TimeoutSec 30 -UseBasicParsing
  $sid = $r.Headers['Mcp-Session-Id']
  if ($sid) { $h['Mcp-Session-Id'] = "$sid" }
  $null = Invoke-WebRequest -Uri $base -Method Post -Headers $h -ContentType 'application/json' -Body '{"jsonrpc":"2.0","method":"notifications/initialized"}' -TimeoutSec 30 -UseBasicParsing

  $call = '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"unreal","arguments":' + $ArgumentsJson + '}}'
  $resp = Invoke-WebRequest -Uri $base -Method Post -Headers $h -ContentType 'application/json' -Body $call -TimeoutSec 300 -UseBasicParsing
  $text = Extract-Json $resp
} finally {
  try {
    if ($sid) {
      $dh = @{ 'X-MCP-Capability-Token' = $token; 'Mcp-Session-Id' = "$sid" }
      Invoke-WebRequest -Uri $base -Method Delete -Headers $dh -TimeoutSec 15 -UseBasicParsing | Out-Null
    }
  } catch { }
}
if ($Raw) { $text; return }
try {
  $obj = $text | ConvertFrom-Json
  if ($obj.result.structuredContent) {
    $obj.result.structuredContent | ConvertTo-Json -Depth 40 -Compress
  } else {
    $text
  }
} catch {
  $text
}
