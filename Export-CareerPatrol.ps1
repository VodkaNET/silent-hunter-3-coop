[CmdletBinding(SupportsShouldProcess)]
param(
    [Parameter(Mandatory)]
    [string] $SavePath,

    [Parameter(Mandatory)]
    [string] $GameDirectory,

    [ValidateSet('English', 'German')]
    [string] $Language = 'English',

    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9_-]{0,39}$')]
    [string] $MissionName = 'CoopCareerPatrol'
)

$ErrorActionPreference = 'Stop'
$culture = [Globalization.CultureInfo]::InvariantCulture

function Read-IniSection([string] $Path, [string] $Section) {
    $values = @{}
    $inSection = $false
    foreach ($line in [IO.File]::ReadLines($Path)) {
        if ($line -match '^\s*\[([^\]]+)\]\s*$') {
            if ($inSection) { break }
            $inSection = $Matches[1] -eq $Section
        } elseif ($inSection -and $line -match '^\s*([A-Za-z0-9_]+)\s*=\s*(.*?)\s*$') {
            if ($values.ContainsKey($Matches[1])) {
                throw "Duplicate field $($Matches[1]) in [$Section] in $Path."
            }
            $values[$Matches[1]] = $Matches[2]
        }
    }
    return $values
}

function Read-Number([hashtable] $Section, [string] $Field) {
    $value = 0.0
    if (-not [double]::TryParse($Section[$Field], [Globalization.NumberStyles]::Float, $culture, [ref] $value) -or
        [double]::IsInfinity($value) -or [double]::IsNaN($value)) {
        throw "Invalid or missing $Field in the career save."
    }
    return $value
}

function New-Boat([string] $Name, [double] $Long, [double] $Lat) {
    return [ordered]@{
        Name = $Name
        Class = $boatClass
        Type = 200
        Origin = 'German'
        Side = 2
        Commander = 1
        CargoExt = -1
        CargoInt = -1
        CfgDate = $start.ToString('yyyyMMdd', $culture)
        DeleteOnLastWaypoint = 'false'
        GameEntryDate = 19380101
        GameEntryTime = 0
        GameExitDate = 19451231
        GameExitTime = 0
        EvolveFromEntryDate = 'false'
        Long = $Long.ToString('F6', $culture)
        Lat = $Lat.ToString('F6', $culture)
        Height = '0.000000'
        Heading = $heading.ToString('F6', $culture)
        Speed = '0.000000'
        CrewRating = 3
        DelayMin = 0
        ReportPosMin = -1
        ReportPosProbability = 100
        RandStartRadius = '0.000000'
        NextWP = 0
    }
}

$save = Get-Item -LiteralPath $SavePath
if ($save.PSIsContainer -or $save.Extension -ne '.psc') {
    throw 'Select the .psc file from the saved career patrol.'
}
$game = Get-Item -LiteralPath $GameDirectory
if (-not $game.PSIsContainer -or -not (Test-Path -LiteralPath (Join-Path $game.FullName 'sh3.exe') -PathType Leaf)) {
    throw 'Select the Silent Hunter III installation folder containing sh3.exe.'
}
$languageFolder = Join-Path $game.FullName "data\MultiMissions\$Language"
if (-not (Test-Path -LiteralPath $languageFolder -PathType Container)) {
    throw "Multiplayer mission folder not found: $languageFolder."
}

$player = Read-IniSection $save.FullName 'PLAYER_SUBMARINE'
$boatName = $player['UnitName']
$boatClass = $player['ClassName']
$grid = $player['PatrolArea']
if ($boatName -notmatch '^[A-Za-z0-9][A-Za-z0-9 ._-]{0,31}$' -or
    $boatClass -notmatch '^SSType[A-Z0-9]+$' -or $grid -notmatch '^[A-Z]{2}\d{2}$') {
    throw 'The save needs a valid submarine name, stock class name and patrol grid.'
}
$submarines = Join-Path $game.FullName 'data\Submarine'
$playableClass = foreach ($file in Get-ChildItem -LiteralPath $submarines -Recurse -File -Filter 'NSS_Uboat*.cfg') {
    $unit = Read-IniSection $file.FullName 'Unit'
    if ($unit['ClassName'] -eq $boatClass -and $unit['HumanPlayable'] -eq 'YES' -and $unit['UnitType'] -eq '200') {
        $file
    }
}
if (-not $playableClass) { throw "Playable submarine not found in this installation: $boatClass." }

$dateFields = foreach ($key in 'CrtYear', 'CrtMonth', 'CrtDay', 'CrtHour', 'CrtMin') {
    $part = 0
    if (-not [int]::TryParse($player[$key], [ref] $part)) { throw "Invalid or missing $key in the career save." }
    $part
}
$start = [datetime]::new($dateFields[0], $dateFields[1], $dateFields[2], $dateFields[3], $dateFields[4], 0)
if ($start.Year -lt 1939 -or $start -ge [datetime]::new(1945, 12, 31)) {
    throw 'The save date is outside the supported SH3 career period.'
}
$departureLong = Read-Number $player 'DeparturePointLong'
$departureLat = Read-Number $player 'DeparturePointLat'
$heading = Read-Number $player 'DeparturePointHeading'
if ($heading -lt 0 -or $heading -ge 360 -or [math]::Abs($departureLong) -gt 25000000 -or
    [math]::Abs($departureLat) -gt 25000000 -or ($departureLong -eq 0 -and $departureLat -eq 0)) {
    throw 'The departure point or heading is invalid.'
}

$guestName = 'Coop Guest'
if ($boatName -eq $guestName) { $guestName = 'Second Boat' }
$angle = $heading * [math]::PI / 180
$gap = 80.0
$hull = Read-IniSection (@($playableClass)[0].FullName) 'Unit'
if ($hull['Length']) {
    $hull['Length'] = $hull['Length'].Split(';')[0]
    $length = Read-Number $hull 'Length'
    if ($length -gt 0 -and $length -lt 500) { $gap = [math]::Max($gap, $length + 3.0) }
}
$sections = [ordered]@{
    Mission = [ordered]@{
        Title = 'Coop Career Departure'
        MissionType = 1
        MissionDataType = 0
        Year = $start.Year
        Month = $start.Month
        Day = $start.Day
        Hour = $start.Hour
        Minute = $start.Minute
        Fog = 0
        FogRand = 0
        Clouds = 1
        CloudsRand = 0
        Precip = 0
        PrecipRand = 0
        WindHeading = 0
        WindSpeed = '4.000000'
        WindRand = 0
        WeatherRndInterval = 5
        SeaType = 0
        Briefing = "Career departure test||Patrol grid: $grid|Host boat: $boatName|Guest boat: $guestName||Both skippers take their own boats. Depart together and verify that both boats can maneuver."
    }
    'Unit 1' = New-Boat $boatName $departureLong $departureLat
    'Unit 2' = New-Boat $guestName ($departureLong + $gap * [math]::Sin($angle)) ($departureLat + $gap * [math]::Cos($angle))
}

$lines = foreach ($section in $sections.GetEnumerator()) {
    "[$($section.Key)]"
    foreach ($field in $section.Value.GetEnumerator()) {
        "$($field.Key)=$($field.Value)"
    }
    ''
}
$mission = "`r`n" + ($lines -join "`r`n")
$directory = Join-Path $languageFolder $MissionName
$destination = Join-Path $directory "$MissionName.mis"
if ($PSCmdlet.ShouldProcess($destination, 'Install generated multiplayer mission')) {
    [IO.Directory]::CreateDirectory($directory) | Out-Null
    if ([IO.File]::Exists($destination)) {
        if ([IO.File]::ReadAllText($destination) -cne $mission) {
            throw 'A different mission exists at this path. Select another -MissionName.'
        }
    } else {
        $temporary = Join-Path $directory ("export-" + [guid]::NewGuid().ToString('N') + '.tmp')
        try {
            [IO.File]::WriteAllText($temporary, $mission, [Text.Encoding]::ASCII)
            [IO.File]::Move($temporary, $destination)
        } finally {
            if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
        }
    }
}

[pscustomobject]@{
    Mission = $destination
    Source = $save.FullName
    Date = $start.ToString('yyyy-MM-dd HH:mm', $culture)
    PatrolGrid = $grid
    HostBoat = $boatName
    GuestBoat = $guestName
    Submarine = $boatClass
}
