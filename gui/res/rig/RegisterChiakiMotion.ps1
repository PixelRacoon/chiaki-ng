param([Parameter(Mandatory=$true)][string]$DefinitionPath)
$ErrorActionPreference = 'Stop'
# Generate with the installed SimHub API, not a guessed checksum.
$uid = [guid]'a3b8c5e1-7f42-4a69-9d26-e53b107c8f94'
$port = 30789
$root = Split-Path -Parent $DefinitionPath
[void][IO.Directory]::CreateDirectory($root)
$mutex = New-Object Threading.Mutex($false, 'Local\ChiakiRigSimHubProfileV1')
$locked = $false
try {
    try { $locked = $mutex.WaitOne(15000) } catch [Threading.AbandonedMutexException] { $locked = $true }
    if (!$locked) { throw 'Another Chiaki profile setup is running.' }
    $dirs = @()
    foreach ($proc in @(Get-Process -Name SimHubWPF -ErrorAction SilentlyContinue)) {
        try { if ($proc.Path) { $dirs += Split-Path -Parent $proc.Path } } catch {}
    }
    foreach ($pf in @([Environment]::GetEnvironmentVariable('ProgramFiles(x86)'), $env:ProgramFiles)) {
        if ($pf) { $dirs += Join-Path $pf 'SimHub' }
    }
    foreach ($reg in @('HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*',
                       'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*',
                       'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*')) {
        foreach ($app in @(Get-ItemProperty $reg -ErrorAction SilentlyContinue | Where-Object { $_.DisplayName -like 'SimHub*' })) {
            if ($app.InstallLocation) { $dirs += $app.InstallLocation }
        }
    }
    $dir = $dirs | Select-Object -Unique | Where-Object {
        (Test-Path -LiteralPath (Join-Path $_ 'SimHub.Plugins.dll')) -and
        (Test-Path -LiteralPath (Join-Path $_ 'Newtonsoft.Json.dll'))
    } | Select-Object -First 1
    if (!$dir) { throw 'SimHub not found. Install SimHub 9.11.5 or later, or start your existing custom installation and retry.' }
    $dir = (Resolve-Path -LiteralPath $dir).Path
    Set-Location -LiteralPath $dir
    [void][Reflection.Assembly]::LoadFrom((Join-Path $dir 'Newtonsoft.Json.dll'))
    $assembly = [Reflection.Assembly]::LoadFrom((Join-Path $dir 'SimHub.Plugins.dll'))
    $manifest = [Activator]::CreateInstance($assembly.GetType('SimHub.Plugins.ExternalSims.ExternalSimManifest', $true))
    $manifest.Name = 'Chiaki Rig Motion (PS5)'
    $manifest.UniqueId = $uid
    $manifest.DefaultUDPPort = $port
    $manifest.TelemetryBehaviour.GameFamily = 1
    $manifest.TelemetryBehaviour.DefaultMaxSpeed = 40.0
    $manifest.TelemetryBehaviour.HasRumbleStripsContactSurface = $false
    if ($manifest.TelemetryBehaviour.PSObject.Properties['AllowGimbleLockSanitizer']) {
        $manifest.TelemetryBehaviour.AllowGimbleLockSanitizer = $false
    }
    $manifest.TelemetryDefinition.LayoutMajorVersion = 1
    $manifest.TelemetryDefinition.LayoutMinorVersion = 0
    $manifest.TelemetryDefinition.Fields.Clear()
    $fieldType = $assembly.GetType('SimHub.Plugins.ExternalSims.Fields.StandardFields.StandardField', $true)
    $enumType = $assembly.GetType('SimHub.Plugins.ExternalSims.Fields.StandardFields.StandardFieldType', $true)
    foreach ($name in @('PitchDegrees','RollDegrees','LocalHeaveMs2')) {
        $field = [Activator]::CreateInstance($fieldType)
        $field.FieldType = [Enum]::Parse($enumType, $name)
        $manifest.TelemetryDefinition.Fields.Add($field)
    }
    $manifest.DetectionProcesses.Clear()
    $detection = [Activator]::CreateInstance($assembly.GetType('SimHub.Plugins.ExternalSims.ExternalSimProcessDetection', $true))
    $detection.ProcessName = 'chiaki'
    $manifest.DetectionProcesses.Add($detection)
    $generator = [Activator]::CreateInstance($assembly.GetType('SimHub.Plugins.ExternalSims.CodeGen.CppWin32Generator', $true))
    $generated = $generator.Generate($manifest)
    if (!$generated -or $manifest.PacketLength -ne 67) { throw "Unexpected SimHub generated packet length: $($manifest.PacketLength)" }
    $tmp = Join-Path $root ('ChiakiRig-' + [guid]::NewGuid().ToString('N') + '.simdef')
    try {
        $manifest.SaveToFile($tmp)
        $saved = Get-Content -LiteralPath $tmp -Raw | ConvertFrom-Json
        $expected = @('PitchDegrees','RollDegrees','LocalHeaveMs2')
        $actual = @($saved.TelemetryDefinition.Fields | ForEach-Object { $_.FieldType })
        if ([guid]$saved.UniqueId -ne $uid -or $saved.DefaultUDPPort -ne $port -or
            $saved.GameSignature -eq 0 -or $saved.TelemetrySignature -eq 0 -or
            $saved.TelemetryDefinition.ProtocolVersion -ne 1 -or
            $saved.TelemetryDefinition.LayoutMajorVersion -ne 1 -or
            $saved.TelemetryDefinition.LayoutMinorVersion -ne 0 -or
            ($actual -join ',') -ne ($expected -join ',')) { throw 'Saved SimHub manifest does not match the Chiaki packet.' }
        Move-Item -LiteralPath $tmp -Destination $DefinitionPath -Force
    } finally { if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force } }
    Write-Output ('Chiaki definition generated: game={0:X8} telemetry={1:X8} packet={2}' -f $manifest.GameSignature,$manifest.TelemetrySignature,$manifest.PacketLength)
} finally {
    if ($locked) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
