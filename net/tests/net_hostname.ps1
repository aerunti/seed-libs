param(
  [string]$Seedc = 'C:\dev\seed-shared\.build\seedc.exe'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('net-hostname-' + [guid]::NewGuid().ToString('N'))
$port = '18732'
$server = $null
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
try {
  Push-Location (Join-Path $root 'net\tests')
  & $Seedc net_hostname_test.sd (Join-Path $tmp 'net_hostname.exe') windows
  if ($LASTEXITCODE -ne 0) { throw 'net-hostname: compile failed' }
  Pop-Location
  $exe = Join-Path $tmp 'net_hostname.exe'
  $log = Join-Path $tmp 'server.log'
  $server = Start-Process -FilePath $exe -ArgumentList @('server', $port) `
    -PassThru -RedirectStandardOutput $log
  $deadline = (Get-Date).AddSeconds(5)
  while ((Get-Date) -lt $deadline) {
    if ((Test-Path $log) -and ((Get-Content $log -Raw) -match 'ready')) { break }
    if ($server.HasExited) { break }
    Start-Sleep -Milliseconds 50
  }
  if ($server.HasExited) { throw 'net-hostname: server exited before listening' }
  $client = (& $exe client $port) -join "`n"
  if ($client.Trim() -ne 'ok') { throw "net-hostname: client output: $client" }
  if (-not $server.WaitForExit(5000)) { throw 'net-hostname: server did not finish' }
  $server = $null
  $output = (Get-Content $log -Raw)
  if ($output -notmatch '(?m)^ok\s*$') {
    throw "net-hostname: server output: $output"
  }
  Write-Output 'net-hostname: ok'
} finally {
  if ($server -ne $null -and -not $server.HasExited) {
    Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
  }
  if ((Get-Location).Path -eq (Join-Path $root 'net\tests')) { Pop-Location }
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
