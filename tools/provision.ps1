[CmdletBinding()]
param(
    [string]$Adb = "adb",
    [string]$Serial = ""
)

$ErrorActionPreference = "Stop"
$Package = "com.example.lvglkitkat"
$Activity = "com.example.lvglkitkat.TokenViewActivity"
$ClientId = "app_EMoamEEZ73f0CkXaXp7hrann"
$DeviceCodeUrl = "https://auth.openai.com/api/accounts/deviceauth/usercode"
$DeviceTokenUrl = "https://auth.openai.com/api/accounts/deviceauth/token"
$OAuthTokenUrl = "https://auth.openai.com/oauth/token"
$RedirectUri = "https://auth.openai.com/deviceauth/callback"
$VerificationUri = "https://auth.openai.com/codex/device"

function Get-AdbPrefix {
    if([string]::IsNullOrWhiteSpace($Serial)) { return @() }
    if($Serial -notmatch '^[A-Za-z0-9._:-]+$') { throw "Invalid ADB serial." }
    return @("-s", $Serial)
}

function Invoke-AdbText {
    param([string[]]$Arguments)
    $allArguments = @(Get-AdbPrefix) + $Arguments
    $output = & $Adb @allArguments 2>&1
    if($LASTEXITCODE -ne 0) { throw "ADB command failed: $($output -join ' ')" }
    return ($output -join "`n")
}

function ConvertFrom-Base64Url {
    param([string]$Value)
    $normalized = $Value.Replace('-', '+').Replace('_', '/')
    switch($normalized.Length % 4) {
        2 { $normalized += '==' }
        3 { $normalized += '=' }
    }
    return [Convert]::FromBase64String($normalized)
}

function Find-AccountId {
    param([object]$TokenResponse)
    if($TokenResponse.account_id) { return [string]$TokenResponse.account_id }
    foreach($tokenName in @("id_token", "access_token")) {
        $token = [string]$TokenResponse.$tokenName
        if([string]::IsNullOrWhiteSpace($token)) { continue }
        $parts = $token.Split('.')
        if($parts.Length -lt 2) { continue }
        try {
            $claimsText = [Text.Encoding]::UTF8.GetString((ConvertFrom-Base64Url $parts[1]))
            $claims = $claimsText | ConvertFrom-Json
            if($claims.chatgpt_account_id) { return [string]$claims.chatgpt_account_id }
            $auth = $claims.'https://api.openai.com/auth'
            if($auth -and $auth.chatgpt_account_id) {
                return [string]$auth.chatgpt_account_id
            }
        }
        catch {
            # Try the other token. Token contents are intentionally never printed.
        }
    }
    throw "Authorization succeeded, but no ChatGPT account id was present."
}

function Invoke-CodexDeviceAuthorization {
    $request = @{ client_id = $ClientId } | ConvertTo-Json -Compress
    $device = Invoke-RestMethod -Method Post -Uri $DeviceCodeUrl `
        -ContentType "application/json" -Body $request
    if(-not $device.device_auth_id -or -not $device.user_code) {
        throw "Codex device authorization returned an unexpected response."
    }

    Write-Host ""
    Write-Host "Open this page and enter the one-time Codex code:" -ForegroundColor Cyan
    Write-Host "  $VerificationUri"
    Write-Host "  Code: $($device.user_code)" -ForegroundColor Yellow
    try { Start-Process $VerificationUri } catch { }

    $interval = 5
    if($device.interval) { $interval = [Math]::Max(2, [int]$device.interval) }
    $deadline = [DateTimeOffset]::UtcNow.AddMinutes(15)
    $authorized = $null
    while([DateTimeOffset]::UtcNow -lt $deadline) {
        Start-Sleep -Seconds $interval
        try {
            $pollBody = @{
                device_auth_id = [string]$device.device_auth_id
                user_code = [string]$device.user_code
            } | ConvertTo-Json -Compress
            $authorized = Invoke-RestMethod -Method Post -Uri $DeviceTokenUrl `
                -ContentType "application/json" -Body $pollBody
            if($authorized.authorization_code) { break }
        }
        catch {
            $status = 0
            if($_.Exception.Response -and $_.Exception.Response.StatusCode) {
                $status = [int]$_.Exception.Response.StatusCode
            }
            if($status -notin @(0, 400, 403, 404, 408, 409, 429)) { throw }
        }
    }
    if(-not $authorized -or -not $authorized.authorization_code) {
        throw "Codex device authorization timed out."
    }

    $exchange = Invoke-RestMethod -Method Post -Uri $OAuthTokenUrl `
        -ContentType "application/x-www-form-urlencoded" -Body @{
            grant_type = "authorization_code"
            code = [string]$authorized.authorization_code
            redirect_uri = $RedirectUri
            client_id = $ClientId
            code_verifier = [string]$authorized.code_verifier
        }
    if(-not $exchange.access_token -or -not $exchange.refresh_token) {
        throw "Codex OAuth token exchange returned an unexpected response."
    }
    $expiresIn = 3600L
    if($exchange.expires_in) { $expiresIn = [long]$exchange.expires_in }
    return @{
        accessToken = [string]$exchange.access_token
        refreshToken = [string]$exchange.refresh_token
        accountId = Find-AccountId $exchange
        expiresAt = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() + ($expiresIn * 1000L)
    }
}

function Read-OpenCodeKey {
    if(-not [string]::IsNullOrWhiteSpace($env:OPENCODE_GO_API_KEY)) {
        return [string]$env:OPENCODE_GO_API_KEY
    }
    $secure = Read-Host "OpenCode Go API Key" -AsSecureString
    $pointer = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
    try {
        return [Runtime.InteropServices.Marshal]::PtrToStringBSTR($pointer)
    }
    finally {
        [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($pointer)
    }
}

function Send-ProvisioningJson {
    param([string]$Payload)
    $prefix = ""
    if(-not [string]::IsNullOrWhiteSpace($Serial)) { $prefix = "-s $Serial " }
    $startInfo = New-Object System.Diagnostics.ProcessStartInfo
    $startInfo.FileName = $Adb
    # API 19 adbd only offers a PTY shell. Feed an interactive run-as shell while capturing and
    # discarding its echo; credential material never appears in the host command line or console.
    $startInfo.Arguments = $prefix + 'shell run-as ' + $Package + ' sh'
    $startInfo.UseShellExecute = $false
    $startInfo.RedirectStandardInput = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    $startInfo.CreateNoWindow = $true
    $process = New-Object System.Diagnostics.Process
    $process.StartInfo = $startInfo
    if(-not $process.Start()) { throw "Unable to start ADB." }
    $process.StandardInput.NewLine = "`n"
    $process.StandardInput.WriteLine('mkdir -p files')
    $process.StandardInput.WriteLine("export TMPDIR=/data/data/$Package/files")
    $process.StandardInput.WriteLine('umask 077')
    $process.StandardInput.WriteLine("cat > files/quota-provision.json <<'TOKEN_VIEW_EOF'")
    $process.StandardInput.WriteLine($Payload)
    $process.StandardInput.WriteLine('TOKEN_VIEW_EOF')
    $process.StandardInput.WriteLine('chmod 600 files/quota-provision.json || exit 41')
    $process.StandardInput.WriteLine('test -s files/quota-provision.json || exit 42')
    $process.StandardInput.WriteLine('exit')
    $process.StandardInput.Close()
    $discardedStdout = $process.StandardOutput.ReadToEnd()
    $discardedStderr = $process.StandardError.ReadToEnd()
    $process.WaitForExit()
    if($process.ExitCode -ne 0) {
        throw "ADB provisioning failed before the private file was verified."
    }
    $discardedStdout = $null
    $discardedStderr = $null
}

Write-Host "Checking the connected debug APK..."
[void](Invoke-AdbText @("get-state"))
[void](Invoke-AdbText @("shell", "run-as", $Package, "id"))

$codex = Invoke-CodexDeviceAuthorization
$openCodeKey = Read-OpenCodeKey
if([string]::IsNullOrWhiteSpace($openCodeKey)) { throw "OpenCode Go API Key is empty." }

$payload = @{
    schemaVersion = 1
    codex = $codex
    opencode = @{ apiKey = $openCodeKey }
} | ConvertTo-Json -Depth 4 -Compress

try {
    Send-ProvisioningJson $payload
    [void](Invoke-AdbText @("shell", "am", "force-stop", $Package))
    [void](Invoke-AdbText @("shell", "am", "start", "-n", "$Package/$Activity"))
    Write-Host "Provisioning delivered. Token View is importing it now." -ForegroundColor Green
}
finally {
    $payload = $null
    $openCodeKey = $null
    $codex = $null
}
