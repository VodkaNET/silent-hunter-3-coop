[CmdletBinding()]
param(
    [string] $ConfigDirectory = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'SH3\data\cfg'),
    [string] $Career,
    [ValidateRange(0, 3600)]
    [int] $WatchSeconds = 0,
    [switch] $TraceGame
)

$ErrorActionPreference = 'Stop'
$culture = [Globalization.CultureInfo]::InvariantCulture

function Read-Sections([IO.FileInfo] $File) {
    $stream = $File.Open([IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
    $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::Default)
    try {
        $sections = [ordered]@{}
        $section = $null
        while ($null -ne ($line = $reader.ReadLine())) {
            if ($line -match '^\s*\[([^\]]+)\]\s*$') {
                $section = @{}
                $sections[$Matches[1]] = $section
            } elseif ($null -ne $section -and $line -match '^\s*([A-Za-z0-9_]+)\s*=\s*(.*?)\s*$') {
                $section[$Matches[1]] = $Matches[2]
            }
        }
        return $sections
    } finally {
        $reader.Dispose()
    }
}

function Get-GameDate([System.Collections.IDictionary] $Fields, [string] $Prefix) {
    $date = @()
    foreach ($part in 'Year','Month','Day','Hour','Min') {
        $value = 0
        if (![int]::TryParse($Fields[$Prefix + $part], [ref] $value)) { return }
        $date += $value
    }
    try {
        return [datetime]::new($date[0], $date[1], $date[2], $date[3], $date[4], 0).ToString('yyyy-MM-ddTHH:mm', $culture)
    } catch [ArgumentOutOfRangeException] {
        # The game initializes EndYear/EndMonth/EndDay to zero before returning.
    }
}

function Get-Decimal([string] $Value) {
    $parsed = [decimal]0
    if ([decimal]::TryParse($Value, [Globalization.NumberStyles]::Number, $culture, [ref] $parsed)) {
        return $parsed
    }
}

function Get-Patrols([IO.DirectoryInfo] $Directory) {
    $patrols = [ordered]@{}
    $priority = @{ prepared = 0; underway = 1; 'awaiting-results' = 2; returned = 3 }
    foreach ($name in 'Patrols.cfg','Patrols_0.cfg') {
        $path = Join-Path $Directory.FullName $name
        try {
            $file = Get-Item -LiteralPath $path
            $sections = Read-Sections $file
        } catch [System.Management.Automation.ItemNotFoundException], [IO.IOException] {
            continue
        }
        foreach ($key in $sections.Keys) {
            if ($key -notmatch '^PATROL \d+$') { continue }
            $fields = $sections[$key]
            $number = 0
            if (![int]::TryParse($fields['PatrolNumber'], [ref] $number) -or $number -lt 0) { continue }
            $start = Get-GameDate $fields 'Start'
            if (!$start) { continue }
            $end = Get-GameDate $fields 'End'
            $returned = $end -and $end -ge $start
            $tonnage = Get-Decimal $fields['TonnageSunk']
            $ships = Get-Decimal $fields['ShipsSunkNb']
            $renown = Get-Decimal $fields['DeltaRenown']
            $finished = $returned -and $null -ne $tonnage -and $null -ne $ships -and $null -ne $renown
            $state = if ($finished) { 'returned' } elseif ($returned) { 'awaiting-results' }
                     elseif ($sections['INIT'] -and $sections['INIT']['Patrols'] -eq '0') { 'prepared' }
                     else { 'underway' }
            # The preparation file can repeat the patrol number with EndYear=0 after the return.
            $previous = $patrols[[string]$number]
            if ($previous -and $priority[$previous.state] -ge $priority[$state]) { continue }
            $counts = [ordered]@{}
            $medals = [ordered]@{}
            if ($finished) {
                foreach ($entry in ($fields.GetEnumerator() | Sort-Object Name)) {
                    if ($entry.Name -like 'NbMedals*') {
                        $count = Get-Decimal $entry.Value
                        if ($count -gt 0) { $medals[$entry.Name] = $count }
                    }
                    if ($entry.Name -notin 'ShipsSunkNb','WarShipsSunkNb','MerchantShipsSunkNb' -and
                        $entry.Name -match '(SunkNb|^SupplyShipNb$|^FuelTankerNb$|^CargoShipNb$|^TroopTransportNb$)') {
                        $count = 0
                        if ([int]::TryParse($entry.Value, [ref] $count) -and $count -gt 0) { $counts[$entry.Name] = $count }
                    }
                }
            }
            $record = [ordered]@{
                patrol = $number
                boat = $fields['SubName']
                grid = $fields['PatrolArea']
                startGmt = $start
                state = $state
                source = $name
            }
            if ($finished) {
                $record.endGmt = $end
                $record.tonnage = $tonnage
                $record.merchantTonnage = Get-Decimal $fields['MerchantTonnageSunk']
                $record.warshipTonnage = Get-Decimal $fields['WarshipTonnageSunk']
                $record.ships = $ships
                $record.warships = Get-Decimal $fields['WarShipsSunkNb']
                $record.merchantShips = Get-Decimal $fields['MerchantShipsSunkNb']
                $record.shipsByType = $counts
                $record.renownChange = $renown
                $record.completedPatrol = $fields['CompletedPatrol']
                $record.reachedGrid = $fields['ReachGridObjCompleted']
                $record.patrolledGrid = $fields['PatrolGridObjCompleted']
                $record.medalCounts = $medals
            }
            $patrols[[string]$number] = $record
        }
    }
    $patrols.Values
}

function Get-Snapshot {
    $root = Join-Path $ConfigDirectory 'Careers'
    $careers = @(if (Test-Path -LiteralPath $root -PathType Container) {
        Get-ChildItem -LiteralPath $root -Directory | Sort-Object Name | ForEach-Object {
            if (!$Career -or $_.Name -eq $Career) {
                [ordered]@{
                    name = $_.Name
                    patrols = @(Get-Patrols $_ | Sort-Object patrol)
                    recentLogs = @(Get-ChildItem -LiteralPath $_.FullName -Filter 'Log_*.cfg' -File |
                        Sort-Object Name | ForEach-Object { @{ name = $_.Name; bytes = $_.Length; modifiedUtc = $_.LastWriteTimeUtc.ToString('o', $culture) } })
                }
            }
        }
    })
    $state = [ordered]@{ careers = $careers }
    if ($TraceGame) {
        $command = Get-Command Get-NetUDPEndpoint -ErrorAction SilentlyContinue
        $state.games = @(Get-Process -Name sh3 -ErrorAction SilentlyContinue | Sort-Object Id | ForEach-Object {
            $game = $_
            $modules = @()
            try { $modules = @($game.Modules | Where-Object { $_.ModuleName -in 'Multiplayer.act','MessageNet.dll','MissionEngine.dll','EnvSim.act' } | ForEach-Object ModuleName | Sort-Object) }
            catch { }
            $ports = @(if ($command) {
                Get-NetUDPEndpoint -OwningProcess $game.Id -ErrorAction SilentlyContinue |
                    ForEach-Object LocalPort | Sort-Object -Unique
            })
            @{ pid = $game.Id; modules = $modules; udpPorts = $ports }
        })
    }
    return $state
}

$clock = [Diagnostics.Stopwatch]::StartNew()
$previous = $null
do {
    $state = Get-Snapshot
    $value = ConvertTo-Json -InputObject $state -Depth 9 -Compress
    if ($value -ne $previous) {
        $previous = $value
        $state.observedUtc = [datetime]::UtcNow.ToString('o', $culture)
        ConvertTo-Json -InputObject $state -Depth 9 -Compress
    }
    if (!$WatchSeconds -or $clock.Elapsed.TotalSeconds -ge $WatchSeconds) { break }
    Start-Sleep -Milliseconds 1000
} while ($true)
