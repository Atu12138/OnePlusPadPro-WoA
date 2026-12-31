# remote_dbg_8765_v2.ps1 - Indestructible HTTP PowerShell debug listener v3 (child-process isolated)
#
# Listens on http://+:8765/ (raw TCP HTTP/1.1 server; no HTTP.SYS URL ACL dependency).
#   GET  /ping  -> 200 "OK" (unauthenticated health check)
#   POST /run   -> execute request body as PowerShell, return output (X-Tok: c41h0ng)
#   POST /      -> same as /run (fallback for older clients)
#
# Hardening (v3 child-isolated):
#   * Every POST script is written to a unique temp .ps1 file ($env:TEMP\rdbg_<guid>.ps1)
#     and executed inside a fresh hidden child powershell.exe process (ProcessStartInfo,
#     UseShellExecute=$false, CreateNoWindow=$true, redirected stdout/stderr read
#     asynchronously via ReadToEndAsync to avoid pipe deadlocks).
#   * A native crash inside the child (e.g. AccessViolation 0xC0000005/-1073741819 or
#     stack overflow) kills only the child; the parent listener stays alive and returns
#     any captured stdout/stderr plus [REMOTE_DBG_CHILD_EXIT=0xC0000005].
#   * Child runs up to a configurable timeout (default 240000 ms, override with env
#     WDRDBG_TIMEOUT_MS); on timeout the whole child process tree is killed (taskkill /T)
#     and the temp .ps1 is always deleted in finally.
#   * Each HTTP connection is handled in its own fresh runspace so concurrent requests
#     never block the accept loop; handler state is always stopped/disposed afterwards.
#   * On startup and every 300s: ensure Windows Firewall inbound TCP 8765 (Profile=Any)
#     + ICMPv4 Echo Request rules exist, and set the active Wi-Fi profile to Private.
#   * Logs startup/errors to C:\WinCaihong\remote_dbg.log (rotated at 1 MiB -> .old).
#   * The accept loop catches transient socket/network errors and recreates the listener.

$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'

$script:RdbgVersion = '3.0-isolated'
$script:LogPath = 'C:\WinCaihong\remote_dbg.log'
$script:LogMaxBytes = 1048576
$script:ApiToken = 'c41h0ng'
$script:ListenPort = 8765
$script:ScriptTimeoutMs = 240000
try {
  $envTimeoutMs = 0
  if ([int]::TryParse([string]$env:WDRDBG_TIMEOUT_MS, [ref]$envTimeoutMs) -and $envTimeoutMs -gt 0) {
    $script:ScriptTimeoutMs = $envTimeoutMs
  }
} catch { }
$script:NetCheckIntervalSec = 300

function Write-RdbgLog {
  param([string]$Message, [string]$Level = 'INFO')
  try {
    $lp = $script:LogPath
    $dir = [System.IO.Path]::GetDirectoryName($lp)
    if ($dir -and -not [System.IO.Directory]::Exists($dir)) { [void][System.IO.Directory]::CreateDirectory($dir) }
    try {
      $fi = New-Object System.IO.FileInfo -ArgumentList $lp
      if ($fi.Exists -and $fi.Length -gt $script:LogMaxBytes) {
        $old = $lp + '.old'
        if ([System.IO.File]::Exists($old)) { [System.IO.File]::Delete($old) }
        [System.IO.File]::Move($lp, $old)
      }
    } catch { }
    $line = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss.fff') + ' [' + $Level + '] [pid ' + $PID + '] ' + $Message + "`r`n"
    for ($i = 0; $i -lt 3; $i++) {
      try { [System.IO.File]::AppendAllText($lp, $line, [System.Text.Encoding]::UTF8); break }
      catch { Start-Sleep -Milliseconds 20 }
    }
  } catch { }
}

function Ensure-FirewallRule {
  param([string]$DisplayName, [string]$ProtocolSpec)
  # ProtocolSpec: 'tcp' (local TCP 8765) or 'icmpv4' (echo request type 8)
  try {
    $rules = @(Get-NetFirewallRule -DisplayName $DisplayName -ErrorAction Stop)
    if ($rules.Count -gt 0) {
      $okCount = 0
      foreach ($r in $rules) {
        try {
          Set-NetFirewallRule -Name $r.Name -Enabled True -Profile Any -Action Allow -Direction Inbound -ErrorAction Stop
          $okCount++
        } catch { }
      }
      if ($okCount -gt 0) { return $true }
    }
  } catch { }
  try {
    if ($ProtocolSpec -eq 'tcp') {
      New-NetFirewallRule -DisplayName $DisplayName -Direction Inbound -Action Allow -Protocol TCP -LocalPort $script:ListenPort -Profile Any -Enabled True -ErrorAction Stop | Out-Null
    } else {
      New-NetFirewallRule -DisplayName $DisplayName -Direction Inbound -Action Allow -Protocol ICMPv4 -IcmpType 8 -Profile Any -Enabled True -ErrorAction Stop | Out-Null
    }
    return $true
  } catch { }
  # netsh fallback (also works if the NetSecurity module is unavailable)
  try {
    $show = (& netsh advfirewall firewall show rule name="$DisplayName" 2>&1 | Out-String)
    if ($show -and ($show.IndexOf($DisplayName) -ge 0)) {
      & netsh advfirewall firewall set rule name="$DisplayName" new enable=yes profile=any action=allow | Out-Null
    } elseif ($ProtocolSpec -eq 'tcp') {
      & netsh advfirewall firewall add rule name="$DisplayName" dir=in action=allow protocol=TCP localport=$($script:ListenPort) profile=any enable=yes | Out-Null
    } else {
      & netsh advfirewall firewall add rule name="$DisplayName" dir=in action=allow protocol=icmpv4:8,any profile=any enable=yes | Out-Null
    }
    return ($LASTEXITCODE -eq 0)
  } catch { return $false }
}

function Ensure-WifiPrivate {
  $changed = @()
  $errors = @()
  $sawWifi = $false
  try { $profiles = @(Get-NetConnectionProfile -ErrorAction Stop) } catch { return 'query-failed' }
  foreach ($p in $profiles) {
    $isWifi = $false
    $alias = [string]$p.InterfaceAlias
    if ($alias -match '(?i)wi-?fi|wlan|wireless') { $isWifi = $true }
    if (-not $isWifi) {
      try {
        $ad = Get-NetAdapter -InterfaceIndex $p.InterfaceIndex -ErrorAction Stop
        try { if ([int]$ad.NdisPhysicalMedium -eq 9) { $isWifi = $true } } catch { }
        if (-not $isWifi -and ([string]$ad.PhysicalMediaType -match '(?i)802\.11|wireless|wi-?fi')) { $isWifi = $true }
        if (-not $isWifi -and ([string]$ad.InterfaceDescription -match '(?i)wi-?fi|wireless|wlan|802\.11')) { $isWifi = $true }
      } catch { }
    }
    if ($isWifi) {
      $sawWifi = $true
      $cur = [string]$p.NetworkCategory
      if ($cur -ne 'Private') {
        try {
          Set-NetConnectionProfile -InterfaceIndex $p.InterfaceIndex -NetworkCategory Private -ErrorAction Stop
          $changed += ($alias + ':' + $cur + '->Private')
        } catch { $errors += ($alias + ':' + $_.Exception.Message) }
      }
    }
  }
  $out = 'found=' + [int]$sawWifi
  if ($changed.Count -gt 0) { $out += ' changed=' + ($changed -join ',') }
  if ($errors.Count -gt 0) { $out += ' errors=' + (($errors -join '; ') -replace '\s+', ' ') }
  return $out
}

function Ensure-NetworkHardening {
  $res = @()
  $tcpOk = Ensure-FirewallRule -DisplayName 'WinCaihong Remote Debug TCP 8765' -ProtocolSpec 'tcp'
  $res += ('fw_tcp8765=' + [int]$tcpOk)
  $icmpOk = Ensure-FirewallRule -DisplayName 'WinCaihong Remote Debug ICMPv4 Echo' -ProtocolSpec 'icmpv4'
  $res += ('fw_icmp=' + [int]$icmpOk)
  $wifi = Ensure-WifiPrivate
  $res += ('wifi={' + $wifi + '}')
  return ($res -join ' ')
}

function New-RdbgListener {
  $l = New-Object System.Net.Sockets.TcpListener -ArgumentList ([System.Net.IPAddress]::Any), $script:ListenPort
  $l.Start(256)
  return $l
}

# ==========================================================================
# Per-connection handler script (run in its own fresh runspace via BeginInvoke)
# ==========================================================================
$HandlerScriptText = @'
param($Client, $LogPath, $ApiToken, $ScriptTimeoutMs)

function Write-HLog {
  param([string]$Message, [string]$Level = 'INFO')
  try {
    $dir = [System.IO.Path]::GetDirectoryName($LogPath)
    if ($dir -and -not [System.IO.Directory]::Exists($dir)) { [void][System.IO.Directory]::CreateDirectory($dir) }
    try {
      $fi = New-Object System.IO.FileInfo -ArgumentList $LogPath
      if ($fi.Exists -and $fi.Length -gt 1048576) {
        $old = $LogPath + '.old'
        if ([System.IO.File]::Exists($old)) { [System.IO.File]::Delete($old) }
        [System.IO.File]::Move($LogPath, $old)
      }
    } catch { }
    $line = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss.fff') + ' [' + $Level + '] [pid ' + $PID + '] ' + $Message + "`r`n"
    for ($i = 0; $i -lt 3; $i++) {
      try { [System.IO.File]::AppendAllText($LogPath, $line, [System.Text.Encoding]::UTF8); break }
      catch { Start-Sleep -Milliseconds 20 }
    }
  } catch { }
}

function Send-HttpResponse {
  param($Stream, [int]$StatusCode, [string]$Reason, [string]$Body = '', [string]$ContentType = 'text/plain; charset=utf-8')
  if ($null -eq $Body) { $Body = '' }
  $bodyBytes = [System.Text.Encoding]::UTF8.GetBytes($Body)
  $head = 'HTTP/1.1 ' + $StatusCode + ' ' + $Reason + "`r`n" +
          'Content-Type: ' + $ContentType + "`r`n" +
          'Content-Length: ' + $bodyBytes.Length + "`r`n" +
          'Connection: close' + "`r`n" +
          'Cache-Control: no-store' + "`r`n" + "`r`n"
  $headBytes = [System.Text.Encoding]::ASCII.GetBytes($head)
  $Stream.Write($headBytes, 0, $headBytes.Length)
  if ($bodyBytes.Length -gt 0) { $Stream.Write($bodyBytes, 0, $bodyBytes.Length) }
  $Stream.Flush()
}

function Stop-RdbgProcessTree {
  param([System.Diagnostics.Process]$Proc)
  if ($null -eq $Proc) { return }
  $alive = $false
  try { $alive = -not $Proc.HasExited } catch { $alive = $false }
  if (-not $alive) { return }
  $procIdToKill = -1
  try { $procIdToKill = [int]$Proc.Id } catch { $procIdToKill = -1 }
  if ($procIdToKill -gt 0) {
    try {
      $sysRoot = $env:SystemRoot
      if ([string]::IsNullOrWhiteSpace($sysRoot)) { $sysRoot = 'C:\Windows' }
      $tkExe = Join-Path $sysRoot 'System32\taskkill.exe'
      if (-not [System.IO.File]::Exists($tkExe)) { $tkExe = 'taskkill.exe' }
      $tkPsi = New-Object System.Diagnostics.ProcessStartInfo
      $tkPsi.FileName = $tkExe
      $tkPsi.Arguments = '/F /T /PID ' + $procIdToKill
      $tkPsi.UseShellExecute = $false
      $tkPsi.CreateNoWindow = $true
      $tkPsi.RedirectStandardOutput = $true
      $tkPsi.RedirectStandardError = $true
      $tk = New-Object System.Diagnostics.Process
      $tk.StartInfo = $tkPsi
      if ($tk.Start()) {
        try { [void]$tk.WaitForExit(5000) } catch { }
      }
      try { $tk.Dispose() } catch { }
    } catch { }
  }
  try { if (-not $Proc.HasExited) { $Proc.Kill() } } catch { }
  try { [void]$Proc.WaitForExit(3000) } catch { }
}

function Invoke-IsolatedScript {
  param([string]$ScriptText, [int]$TimeoutMs)
  $sb = New-Object System.Text.StringBuilder
  $tmpFile = $null
  $proc = $null
  $outTask = $null
  $errTask = $null
  $timedOut = $false
  $exitCode = 0
  $exitHex = '0x00000000'
  try {
    if ($null -eq $ScriptText) { $ScriptText = '' }
    if ($ScriptText.Length -gt 0 -and $ScriptText[0] -eq [char]0xFEFF) { $ScriptText = $ScriptText.Substring(1) }

    # Prepend a UTF-8 console output prologue so child stdout/stderr decode as UTF-8,
    # but never before top-level param()/CmdletBinding/using declarations (would break parsing).
    $probe = $ScriptText
    while ($true) {
      $probe = $probe.TrimStart()
      if ($probe.StartsWith('#')) {
        $nl = $probe.IndexOf("`n")
        if ($nl -lt 0) { $probe = ''; break }
        $probe = $probe.Substring($nl + 1)
        continue
      }
      if ($probe.StartsWith('<#')) {
        $cend = $probe.IndexOf('#>')
        if ($cend -lt 0) { $probe = ''; break }
        $probe = $probe.Substring($cend + 2)
        continue
      }
      break
    }
    $canPrepend = $true
    if ($probe -match '^param\b' -or $probe -match '^\[CmdletBinding' -or $probe -match '^using\b') { $canPrepend = $false }
    $prologue = ''
    if ($canPrepend) {
      $prologue = "try { [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding -ArgumentList `$false } catch { }`r`n" +
                  "try { `$OutputEncoding = [Console]::OutputEncoding } catch { }`r`n"
    }

    $tmpDir = $env:TEMP
    if ([string]::IsNullOrWhiteSpace($tmpDir)) { $tmpDir = [System.IO.Path]::GetTempPath() }
    if (-not [System.IO.Directory]::Exists($tmpDir)) { [void][System.IO.Directory]::CreateDirectory($tmpDir) }
    $tmpFile = Join-Path $tmpDir ('rdbg_' + [Guid]::NewGuid().ToString('N') + '.ps1')
    $utf8Bom = New-Object System.Text.UTF8Encoding -ArgumentList $true
    [System.IO.File]::WriteAllText($tmpFile, ($prologue + $ScriptText), $utf8Bom)

    $sysRoot2 = $env:SystemRoot
    if ([string]::IsNullOrWhiteSpace($sysRoot2)) { $sysRoot2 = 'C:\Windows' }
    $psExe = Join-Path $sysRoot2 'System32\WindowsPowerShell\v1.0\powershell.exe'
    if (-not [System.IO.File]::Exists($psExe)) { $psExe = 'powershell.exe' }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $psExe
    $psi.Arguments = '-NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File "' + $tmpFile + '"'
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardInput = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = [System.Text.Encoding]::UTF8
    $psi.StandardErrorEncoding = [System.Text.Encoding]::UTF8
    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    if (-not $proc.Start()) { throw 'failed to start child powershell.exe' }

    # Asynchronous pipe drain (avoids stdout/stderr pipe deadlock while child runs).
    $outTask = $proc.StandardOutput.ReadToEndAsync()
    $errTask = $proc.StandardError.ReadToEndAsync()

    if ($TimeoutMs -gt 0) {
      if (-not ($proc.WaitForExit($TimeoutMs))) {
        $timedOut = $true
        Stop-RdbgProcessTree $proc
      }
    } else {
      $proc.WaitForExit()
    }
    try { [void]$proc.WaitForExit(3000) } catch { }

    if (-not $timedOut) {
      try { $exitCode = [int]$proc.ExitCode } catch { $exitCode = -1 }
      try {
        $exitU = [uint32](([int64]$exitCode) -band [int64]4294967295)
        $exitHex = '0x' + $exitU.ToString('X8')
      } catch {
        $exitHex = '0x' + ([string]$exitCode)
      }
    }

    $outText = ''
    $errText = ''
    if ($null -ne $outTask) {
      try { if ($outTask.Wait(5000)) { $outText = [string]$outTask.Result } } catch { }
    }
    if ($null -ne $errTask) {
      try { if ($errTask.Wait(5000)) { $errText = [string]$errTask.Result } } catch { }
    }
    if ($null -eq $outText) { $outText = '' }
    if ($null -eq $errText) { $errText = '' }

    if ($outText.Length -gt 0) {
      [void]$sb.Append($outText)
      if (-not $outText.EndsWith("`n")) { [void]$sb.AppendLine() }
    }
    if ($errText.Length -gt 0) {
      [void]$sb.Append($errText)
      if (-not $errText.EndsWith("`n")) { [void]$sb.AppendLine() }
    }
    if ($timedOut) {
      [void]$sb.AppendLine('ERROR: script timed out after ' + $TimeoutMs + ' ms')
    } elseif ($exitCode -ne 0) {
      if ($sb.Length -gt 0 -and -not $sb.ToString().EndsWith("`n")) { [void]$sb.AppendLine() }
      [void]$sb.AppendLine('[REMOTE_DBG_CHILD_EXIT=' + $exitHex + ']')
    }
  } catch {
    [void]$sb.AppendLine('ERROR: ' + $_.Exception.ToString())
  } finally {
    if ($null -ne $proc) {
      try { if (-not $proc.HasExited) { Stop-RdbgProcessTree $proc } } catch { }
      try { $proc.Dispose() } catch { }
    }
    if ($tmpFile) {
      for ($ci = 0; $ci -lt 3; $ci++) {
        try {
          if ([System.IO.File]::Exists($tmpFile)) { [System.IO.File]::Delete($tmpFile) }
          break
        } catch { Start-Sleep -Milliseconds 50 }
      }
    }
  }
  return $sb.ToString()
}

$stream = $null
$sw = [System.Diagnostics.Stopwatch]::StartNew()
try {
  $Client.NoDelay = $true
  $stream = $Client.GetStream()
  $stream.ReadTimeout = 15000
  $stream.WriteTimeout = 30000

  $ms = New-Object System.IO.MemoryStream
  $buf = New-Object byte[] 8192
  $headEnd = -1
  while ($headEnd -lt 0 -and $ms.Length -lt 65536) {
    $n = $stream.Read($buf, 0, $buf.Length)
    if ($n -le 0) { break }
    $ms.Write($buf, 0, $n)
    $allNow = $ms.ToArray()
    for ($i = 3; $i -lt $allNow.Length; $i++) {
      if ($allNow[$i - 3] -eq 13 -and $allNow[$i - 2] -eq 10 -and $allNow[$i - 1] -eq 13 -and $allNow[$i] -eq 10) { $headEnd = $i; break }
    }
  }
  if ($headEnd -lt 0) {
    try { Send-HttpResponse $stream 400 'Bad Request' 'bad request' } catch { }
    return
  }
  $all = $ms.ToArray()
  $headerLen = $headEnd - 3
  $headText = [System.Text.Encoding]::ASCII.GetString($all, 0, $headerLen)
  $lines = $headText -split "`r`n"
  if ($lines.Length -lt 1) {
    Send-HttpResponse $stream 400 'Bad Request' 'bad request'
    return
  }
  $reqParts = $lines[0] -split ' '
  if ($reqParts.Length -lt 2) {
    Send-HttpResponse $stream 400 'Bad Request' 'bad request'
    return
  }
  $method = $reqParts[0].ToUpperInvariant()
  $target = $reqParts[1]
  if ($target -match '^[a-zA-Z][a-zA-Z0-9+.-]*://') {
    try { $u = [System.Uri]$target; $target = $u.AbsolutePath } catch { }
  }
  $path = $target
  $q = $path.IndexOf('?')
  if ($q -ge 0) { $path = $path.Substring(0, $q) }
  $pathLower = $path.ToLowerInvariant()

  $headers = @{}
  for ($li = 1; $li -lt $lines.Length; $li++) {
    $ln = $lines[$li]
    $ci = $ln.IndexOf(':')
    if ($ci -gt 0) {
      $hn = $ln.Substring(0, $ci).Trim().ToLowerInvariant()
      $hv = $ln.Substring($ci + 1).Trim()
      $headers[$hn] = $hv
    }
  }
  $contentLength = [int64]0
  if ($headers.ContainsKey('content-length')) {
    $parsedLen = [int64]0
    if ([int64]::TryParse([string]$headers['content-length'], [ref]$parsedLen)) { $contentLength = $parsedLen }
  }
  if ($contentLength -lt 0 -or $contentLength -gt 33554432) {
    try { Send-HttpResponse $stream 413 'Payload Too Large' 'payload too large' } catch { }
    return
  }
  if ($headers.ContainsKey('expect')) {
    if (([string]$headers['expect']).ToLowerInvariant().Contains('100-continue')) {
      $cont = [System.Text.Encoding]::ASCII.GetBytes("HTTP/1.1 100 Continue`r`n`r`n")
      $stream.Write($cont, 0, $cont.Length)
      $stream.Flush()
    }
  }

  $body = [byte[]]::new([int]$contentLength)
  $bodyStart = $headEnd + 1
  $pre = 0
  if ($bodyStart -lt $all.Length) {
    $pre = [int]($all.Length - $bodyStart)
    if ($pre -gt [int]$contentLength) { $pre = [int]$contentLength }
    if ($pre -gt 0) { [Array]::Copy($all, $bodyStart, $body, 0, $pre) }
  }
  $off = $pre
  while ($off -lt $body.Length) {
    $n = $stream.Read($body, $off, $body.Length - $off)
    if ($n -le 0) { break }
    $off += $n
  }

  if ($method -eq 'GET' -and ($pathLower -eq '/ping' -or $pathLower -eq '/ping/')) {
    Send-HttpResponse $stream 200 'OK' 'OK'
    return
  }

  if ($method -eq 'POST' -and ($pathLower -eq '/run' -or $pathLower -eq '/run/' -or $pathLower -eq '/' -or $pathLower -eq '')) {
    $tok = ''
    if ($headers.ContainsKey('x-tok')) { $tok = [string]$headers['x-tok'] }
    if ($tok -cne $ApiToken) {
      Send-HttpResponse $stream 403 'Forbidden' 'forbidden'
      Write-HLog ('POST ' + $path + ' 403 bad token') 'WARN'
      return
    }
    $scriptText = [System.Text.Encoding]::UTF8.GetString($body, 0, $off)
    if ([string]::IsNullOrWhiteSpace($scriptText)) {
      Send-HttpResponse $stream 400 'Bad Request' 'empty script'
      return
    }
    $result = Invoke-IsolatedScript $scriptText $ScriptTimeoutMs
    if ($null -eq $result) { $result = '' }
    if ($result.Length -gt 8388608) { $result = $result.Substring(0, 8388608) + "`n[truncated]" }
    Send-HttpResponse $stream 200 'OK' $result
    Write-HLog ('POST ' + $path + ' 200 in=' + $off + ' out=' + $result.Length + ' ms=' + $sw.ElapsedMilliseconds)
    return
  }

  Send-HttpResponse $stream 404 'Not Found' 'not found'
} catch {
  Write-HLog ('request error: ' + $_.Exception.Message) 'ERROR'
  try { if ($null -ne $stream) { Send-HttpResponse $stream 500 'Internal Server Error' ('error: ' + $_.Exception.Message) } } catch { }
} finally {
  try { if ($null -ne $stream) { $stream.Close() } } catch { }
  try { $Client.Close() } catch { }
}
'@

# ==========================================================================
# Main listener loop
# ==========================================================================
Write-RdbgLog ('=== remote_dbg_8765_v2 start version=' + $script:RdbgVersion + ' mode=child-isolated timeoutMs=' + $script:ScriptTimeoutMs + ' port=' + $script:ListenPort + ' ps=' + $PSVersionTable.PSVersion.ToString() + ' os=' + [Environment]::OSVersion.VersionString + ' ===')

$listener = $null
$lastBindLog = [DateTime]::MinValue
while ($null -eq $listener) {
  try {
    $listener = New-RdbgListener
  } catch {
    $now = Get-Date
    if (($now - $lastBindLog).TotalSeconds -ge 30) {
      Write-RdbgLog ('listen http://+:' + $script:ListenPort + '/ failed: ' + $_.Exception.Message + ' (retry every 2s)') 'WARN'
      $lastBindLog = $now
    }
    $listener = $null
    Start-Sleep -Seconds 2
  }
}
Write-RdbgLog ('listening on http://+:' + $script:ListenPort + '/ (pid=' + $PID + ')')

$handlers = New-Object System.Collections.ArrayList
$nextNetCheck = [DateTime]::MinValue
$lastNetSummary = ''

while ($true) {
  try {
    $now = Get-Date
    if ($now -ge $nextNetCheck) {
      try {
        $summary = Ensure-NetworkHardening
        if ($summary -ne $lastNetSummary) {
          Write-RdbgLog ('netcheck: ' + $summary)
          $lastNetSummary = $summary
        }
      } catch {
        Write-RdbgLog ('netcheck error: ' + $_.Exception.Message) 'ERROR'
      }
      $nextNetCheck = (Get-Date).AddSeconds($script:NetCheckIntervalSec)
    }

    # Purge finished handler runspaces (and hard-stop anything older than 30 min).
    if ($handlers.Count -gt 0) {
      $completed = @()
      foreach ($h in $handlers.ToArray()) {
        $finished = $false
        try { $finished = [bool]$h.Async.IsCompleted } catch { $finished = $true }
        if (-not $finished) {
          try { if (((Get-Date) - $h.Started).TotalMinutes -gt 30) { $finished = $true } } catch { }
        }
        if ($finished) { $completed += $h }
      }
      foreach ($h in $completed) {
        $isDone = $false
        try { $isDone = [bool]$h.Async.IsCompleted } catch { }
        if (-not $isDone) { try { $h.PS.Stop() } catch { } }
        try { [void]$h.PS.EndInvoke($h.Async) } catch { }
        try { $h.PS.Dispose() } catch { }
        try { [void]$handlers.Remove($h) } catch { }
      }
    }

    if ($listener.Pending()) {
      $client = $listener.AcceptTcpClient()
      $ps = $null
      try {
        $ps = [System.Management.Automation.PowerShell]::Create()
        [void]$ps.AddScript($HandlerScriptText)
        [void]$ps.AddArgument($client)
        [void]$ps.AddArgument($script:LogPath)
        [void]$ps.AddArgument($script:ApiToken)
        [void]$ps.AddArgument($script:ScriptTimeoutMs)
        $async = $ps.BeginInvoke()
        [void]$handlers.Add(@{ PS = $ps; Async = $async; Started = (Get-Date) })
      } catch {
        Write-RdbgLog ('handler spawn error: ' + $_.Exception.Message) 'ERROR'
        try { $client.Close() } catch { }
        try { if ($null -ne $ps) { $ps.Dispose() } } catch { }
      }
      continue
    }

    Start-Sleep -Milliseconds 30
  } catch {
    Write-RdbgLog ('main loop error: ' + $_.Exception.Message) 'ERROR'
    Start-Sleep -Milliseconds 500

    $listenerOk = $false
    try {
      if ($null -ne $listener) {
        [void]$listener.Pending()
        $listenerOk = $true
      }
    } catch { $listenerOk = $false }

    if (-not $listenerOk) {
      try { if ($null -ne $listener) { $listener.Stop() } } catch { }
      $listener = $null
      $lastBindLog = [DateTime]::MinValue
      while ($null -eq $listener) {
        try {
          $listener = New-RdbgListener
          Write-RdbgLog ('listener recreated on port ' + $script:ListenPort)
        } catch {
          $now2 = Get-Date
          if (($now2 - $lastBindLog).TotalSeconds -ge 30) {
            Write-RdbgLog ('listener recreate failed: ' + $_.Exception.Message) 'WARN'
            $lastBindLog = $now2
          }
          $listener = $null
          Start-Sleep -Seconds 2
        }
      }
    }
  }
}