<#
.SYNOPSIS
  Сбор диагностики мультиплеера Civilization V (для форка Tournament Mod).

.DESCRIPTION
  start   - включает логи игры в config.ini, пишет мониторинг (фокус окна / Alt+Tab, зависание окна,
            CPU, память, пинг до других игроков), пока открыта игра; после выхода из игры сам собирает архив.
  collect - только собрать архив (логи, автосейвы, мониторинг, сведения о системе и версии мода).
  enable  - только включить логи в config.ini.
  restore - вернуть config.ini из резервной копии, сделанной командой enable/start.

  Результат: zip на рабочем столе. Его нужно отправить тому, кто разбирает баги.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File civ5-mpdiag.ps1 start -Peers 10.147.17.2,10.147.17.3
#>
param(
    [ValidateSet('start', 'collect', 'enable', 'restore')]
    [string]$Action = 'start',
    # Адреса других игроков (например, ZeroTier/Tailscale/Radmin IP) для замеров пинга
    [string[]]$Peers = @(),
    # Сколько секунд ждать запуска игры в режиме start
    [int]$WaitForGameSeconds = 600
)

$ErrorActionPreference = 'Stop'
$ScriptVersion = '1'
# Через -File список приходит одной строкой "a,b": разбиваем сами
$Peers = @($Peers | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })

# ---------------------------------------------------------------------------------------------
# Пути
# ---------------------------------------------------------------------------------------------
$Documents = [Environment]::GetFolderPath('MyDocuments')
$CivUserDir = Join-Path $Documents "My Games\Sid Meier's Civilization V"
$ConfigIni = Join-Path $CivUserDir 'config.ini'
$ConfigBackup = Join-Path $CivUserDir 'config.ini.mpdiag-backup'
$LogsDir = Join-Path $CivUserDir 'Logs'
$DiagRoot = Join-Path $Documents 'Civ5MPDiag'
$CivProcessNames = @('CivilizationV', 'CivilizationV_DX11', 'CivilizationV_Tablet')

# Ключи config.ini, которые включаем. Ставим только те, что уже есть в файле: незнакомые ключи не добавляем.
# LoggingEnabled обязателен: без него игра (и наш MP_DIAG.log) ничего не пишет.
$LogKeys = [ordered]@{
    'LoggingEnabled' = '1'
    'MessageLog'     = '1'
}

function Write-Info([string]$Text) { Write-Host "[mpdiag] $Text" }
function Write-Warn2([string]$Text) { Write-Host "[mpdiag] $Text" -ForegroundColor Yellow }

function Get-UtcStamp { return [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ss.fffZ') }

# ---------------------------------------------------------------------------------------------
# config.ini
# ---------------------------------------------------------------------------------------------
function Enable-GameLogging {
    if (-not (Test-Path -LiteralPath $ConfigIni)) {
        Write-Warn2 "Не найден $ConfigIni. Запустите Civilization V один раз, закройте её и повторите."
        return $false
    }
    if (-not (Test-Path -LiteralPath $ConfigBackup)) {
        Copy-Item -LiteralPath $ConfigIni -Destination $ConfigBackup
        Write-Info "Резервная копия config.ini: $ConfigBackup"
    }
    $lines = [System.IO.File]::ReadAllLines($ConfigIni, [System.Text.Encoding]::Default)
    $changed = $false
    foreach ($key in $LogKeys.Keys) {
        $value = $LogKeys[$key]
        $found = $false
        for ($i = 0; $i -lt $lines.Length; $i++) {
            if ($lines[$i] -match ("^\s*" + [regex]::Escape($key) + "\s*=\s*(.*)$")) {
                $found = $true
                if ($Matches[1].Trim() -ne $value) {
                    $lines[$i] = "$key = $value"
                    $changed = $true
                }
            }
        }
        if ($found) { Write-Info "config.ini: $key = $value" }
        else { Write-Warn2 "config.ini: ключа $key нет в файле, пропускаю" }
    }
    if ($changed) {
        [System.IO.File]::WriteAllLines($ConfigIni, $lines, [System.Text.Encoding]::Default)
        Write-Info 'config.ini обновлён. Если игра уже запущена, перезапустите её, чтобы логи включились.'
    }
    return $true
}

function Restore-GameConfig {
    if (Test-Path -LiteralPath $ConfigBackup) {
        Copy-Item -LiteralPath $ConfigBackup -Destination $ConfigIni -Force
        Remove-Item -LiteralPath $ConfigBackup
        Write-Info 'config.ini восстановлен из резервной копии.'
    }
    else {
        Write-Warn2 'Резервной копии config.ini нет, восстанавливать нечего.'
    }
}

# ---------------------------------------------------------------------------------------------
# WinAPI для фокуса окна и зависания
# ---------------------------------------------------------------------------------------------
Add-Type -Namespace MPDiag -Name Win32 -MemberDefinition @'
[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);
[DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hWnd);
[DllImport("user32.dll")] public static extern bool IsHungAppWindow(IntPtr hWnd);
'@

function Get-CivProcess {
    foreach ($name in $CivProcessNames) {
        $p = Get-Process -Name $name -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($p) { return $p }
    }
    return $null
}

function Get-ForegroundPid {
    $hwnd = [MPDiag.Win32]::GetForegroundWindow()
    [uint32]$fgPid = 0
    [void][MPDiag.Win32]::GetWindowThreadProcessId($hwnd, [ref]$fgPid)
    return [int]$fgPid
}

# ---------------------------------------------------------------------------------------------
# Мониторинг
# ---------------------------------------------------------------------------------------------
function Start-Monitor([string]$SessionDir) {
    $csvPath = Join-Path $SessionDir 'monitor.csv'
    $eventsPath = Join-Path $SessionDir 'events.log'

    Write-Info "Жду запуска игры (до $WaitForGameSeconds с)..."
    $deadline = (Get-Date).AddSeconds($WaitForGameSeconds)
    $proc = Get-CivProcess
    while (-not $proc -and (Get-Date) -lt $deadline) {
        Start-Sleep -Seconds 2
        $proc = Get-CivProcess
    }
    if (-not $proc) {
        Write-Warn2 'Игра так и не запустилась, мониторинг не начат.'
        return
    }

    Write-Info "Игра найдена: $($proc.ProcessName) (PID $($proc.Id)). Мониторинг идёт; окно можно свернуть, НЕ закрывайте его."
    Write-Info 'Когда закончите играть, просто выйдите из игры: архив соберётся сам.'
    Add-Content -LiteralPath $eventsPath -Value "$(Get-UtcStamp) START pid=$($proc.Id) name=$($proc.ProcessName) peers=$($Peers -join ',')"

    'utc,civ_focused,civ_minimized,civ_hung,civ_cpu_percent,civ_working_set_mb,civ_private_mb,civ_threads,civ_handles,system_cpu_percent,foreground_process' |
        Set-Content -LiteralPath $csvPath -Encoding UTF8

    $cores = [Environment]::ProcessorCount
    $lastCpu = $proc.TotalProcessorTime
    $lastTime = Get-Date
    $lastFocused = $null
    $lastHung = $null
    $lastMinimized = $null
    $pinger = New-Object System.Net.NetworkInformation.Ping
    $tick = 0

    $sysCpu = $null
    try { $sysCpu = New-Object System.Diagnostics.PerformanceCounter('Processor', '% Processor Time', '_Total'); [void]$sysCpu.NextValue() } catch { $sysCpu = $null }

    while ($true) {
        Start-Sleep -Milliseconds 1000
        $tick++
        try { $proc.Refresh() } catch { }
        if ($proc.HasExited) {
            Add-Content -LiteralPath $eventsPath -Value "$(Get-UtcStamp) EXIT code=$($proc.ExitCode)"
            Write-Info 'Игра закрыта, мониторинг остановлен.'
            break
        }

        $now = Get-Date
        $cpu = $proc.TotalProcessorTime
        $cpuPercent = [math]::Round((($cpu - $lastCpu).TotalMilliseconds / [math]::Max(1, ($now - $lastTime).TotalMilliseconds)) * 100 / $cores, 1)
        $lastCpu = $cpu
        $lastTime = $now

        $hwnd = $proc.MainWindowHandle
        $fgPid = Get-ForegroundPid
        $focused = ($fgPid -eq $proc.Id)
        $minimized = $false
        $hung = $false
        if ($hwnd -ne [IntPtr]::Zero) {
            $minimized = [MPDiag.Win32]::IsIconic($hwnd)
            $hung = [MPDiag.Win32]::IsHungAppWindow($hwnd)
        }
        $fgName = ''
        if (-not $focused -and $fgPid -gt 0) {
            $fg = Get-Process -Id $fgPid -ErrorAction SilentlyContinue
            if ($fg) { $fgName = $fg.ProcessName }
        }
        $systemCpu = ''
        if ($sysCpu) { $systemCpu = [math]::Round($sysCpu.NextValue(), 1) }

        if ($focused -ne $lastFocused) {
            if ($focused) { $what = 'FOCUS_GAINED' } else { $what = "FOCUS_LOST to=$fgName" }
            Add-Content -LiteralPath $eventsPath -Value "$(Get-UtcStamp) $what"
            $lastFocused = $focused
        }
        if ($minimized -ne $lastMinimized) {
            Add-Content -LiteralPath $eventsPath -Value "$(Get-UtcStamp) MINIMIZED=$minimized"
            $lastMinimized = $minimized
        }
        if ($hung -ne $lastHung) {
            Add-Content -LiteralPath $eventsPath -Value "$(Get-UtcStamp) WINDOW_HUNG=$hung"
            $lastHung = $hung
        }

        $row = '{0},{1},{2},{3},{4},{5},{6},{7},{8},{9},{10}' -f (Get-UtcStamp), [int]$focused, [int]$minimized, [int]$hung, $cpuPercent,
            [math]::Round($proc.WorkingSet64 / 1MB), [math]::Round($proc.PrivateMemorySize64 / 1MB), $proc.Threads.Count, $proc.HandleCount, $systemCpu, $fgName
        Add-Content -LiteralPath $csvPath -Value $row

        # Пинг до других игроков раз в 5 секунд
        if ($Peers.Count -gt 0 -and ($tick % 5) -eq 0) {
            foreach ($peer in $Peers) {
                $ms = -1
                try {
                    $reply = $pinger.Send($peer, 800)
                    if ($reply.Status -eq 'Success') { $ms = $reply.RoundtripTime }
                } catch { }
                Add-Content -LiteralPath $eventsPath -Value "$(Get-UtcStamp) PING $peer ms=$ms"
            }
        }
    }
}

# ---------------------------------------------------------------------------------------------
# Сведения о системе и установленном моде
# ---------------------------------------------------------------------------------------------
function Get-CivInstallDirs {
    $dirs = @()
    $steamPath = $null
    try { $steamPath = (Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam' -Name SteamPath -ErrorAction Stop).SteamPath } catch { }
    $libraries = @()
    if ($steamPath) {
        $libraries += $steamPath
        $vdf = Join-Path $steamPath 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches((Get-Content -LiteralPath $vdf -Raw), '"path"\s+"([^"]+)"')) {
                $libraries += $m.Groups[1].Value.Replace('\\', '\')
            }
        }
    }
    $libraries += 'C:\Program Files (x86)\Steam'
    foreach ($lib in ($libraries | Sort-Object -Unique)) {
        $d = Join-Path $lib "steamapps\common\Sid Meier's Civilization V"
        if (Test-Path -LiteralPath $d) { $dirs += (Resolve-Path -LiteralPath $d).Path }
    }
    return $dirs | Sort-Object -Unique
}

function Write-SystemInfo([string]$Path) {
    $out = New-Object System.Collections.Generic.List[string]
    $out.Add("collected_utc: $(Get-UtcStamp)")
    $out.Add("script_version: $ScriptVersion")
    $out.Add("computer_timezone: $([TimeZoneInfo]::Local.Id)")
    try {
        $os = Get-CimInstance Win32_OperatingSystem
        $out.Add("os: $($os.Caption) $($os.Version) build $($os.BuildNumber)")
        $out.Add("ram_total_gb: $([math]::Round($os.TotalVisibleMemorySize / 1MB, 1))")
        foreach ($c in Get-CimInstance Win32_Processor) { $out.Add("cpu: $($c.Name) cores=$($c.NumberOfCores) threads=$($c.NumberOfLogicalProcessors)") }
        foreach ($g in Get-CimInstance Win32_VideoController) { $out.Add("gpu: $($g.Name) driver=$($g.DriverVersion) mode=$($g.CurrentHorizontalResolution)x$($g.CurrentVerticalResolution)@$($g.CurrentRefreshRate)") }
    }
    catch { $out.Add("system_info_error: $($_.Exception.Message)") }

    # Версия мода у всех должна совпадать: сравниваем хэши DLL
    foreach ($install in Get-CivInstallDirs) {
        $out.Add("civ5_install: $install")
        $dlc = Join-Path $install 'Assets\DLC'
        if (Test-Path -LiteralPath $dlc) {
            foreach ($dll in Get-ChildItem -LiteralPath $dlc -Recurse -Filter 'CvGameCore_Expansion2.dll' -ErrorAction SilentlyContinue) {
                $hash = (Get-FileHash -LiteralPath $dll.FullName -Algorithm SHA256).Hash
                $out.Add("mod_dll: $($dll.FullName) size=$($dll.Length) modified=$($dll.LastWriteTimeUtc.ToString('u')) sha256=$hash")
            }
        }
    }
    [System.IO.File]::WriteAllLines($Path, $out, [System.Text.Encoding]::UTF8)
}

# ---------------------------------------------------------------------------------------------
# Сбор архива
# ---------------------------------------------------------------------------------------------
function Invoke-Collect([string]$SessionDir) {
    $stamp = [DateTime]::Now.ToString('yyyyMMdd-HHmmss')
    $staging = Join-Path $env:TEMP "civ5-mpdiag-$stamp"
    New-Item -ItemType Directory -Path $staging -Force | Out-Null

    # Логи игры (копируем, потому что игра может держать файлы открытыми)
    if (Test-Path -LiteralPath $LogsDir) {
        $dst = Join-Path $staging 'Logs'
        New-Item -ItemType Directory -Path $dst -Force | Out-Null
        foreach ($f in Get-ChildItem -LiteralPath $LogsDir -File -ErrorAction SilentlyContinue) {
            try { Copy-Item -LiteralPath $f.FullName -Destination $dst } catch { Write-Warn2 "Не удалось скопировать $($f.Name): $($_.Exception.Message)" }
        }
        if (-not (Test-Path -LiteralPath (Join-Path $LogsDir 'MP_DIAG.log'))) {
            Write-Warn2 'MP_DIAG.log не найден: либо стоит сборка мода без диагностики, либо логи были выключены во время игры.'
        }
    }
    else {
        Write-Warn2 "Папки логов нет: $LogsDir (логи выключены?)"
    }

    # Два последних автосейва мультиплеера
    $autoDirs = @((Join-Path $CivUserDir 'Saves\multi\auto'), (Join-Path $CivUserDir 'Saves\hotseat\auto'))
    $saveDst = Join-Path $staging 'Saves'
    foreach ($dir in $autoDirs) {
        if (Test-Path -LiteralPath $dir) {
            New-Item -ItemType Directory -Path $saveDst -Force | Out-Null
            Get-ChildItem -LiteralPath $dir -File | Sort-Object LastWriteTime -Descending | Select-Object -First 2 |
                ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $saveDst }
        }
    }

    if (Test-Path -LiteralPath $ConfigIni) { Copy-Item -LiteralPath $ConfigIni -Destination $staging }
    if ($SessionDir -and (Test-Path -LiteralPath $SessionDir)) {
        Copy-Item -LiteralPath $SessionDir -Destination (Join-Path $staging 'monitor') -Recurse
    }
    Write-SystemInfo (Join-Path $staging 'system.txt')

    $desktop = [Environment]::GetFolderPath('Desktop')
    $zip = Join-Path $desktop "civ5-mpdiag-$($env:COMPUTERNAME)-$stamp.zip"
    Compress-Archive -Path (Join-Path $staging '*') -DestinationPath $zip -Force
    Remove-Item -LiteralPath $staging -Recurse -Force
    Write-Info "Готово: $zip"
    Write-Info 'Отправьте этот файл тому, кто разбирает баги.'
}

# ---------------------------------------------------------------------------------------------
switch ($Action) {
    'enable' { [void](Enable-GameLogging) }
    'restore' { Restore-GameConfig }
    'collect' { Invoke-Collect $null }
    'start' {
        [void](Enable-GameLogging)
        if (Get-CivProcess) {
            Write-Warn2 'Игра уже запущена. Если логи были выключены до её запуска, MP_DIAG.log не появится: перезапустите игру.'
        }
        $sessionDir = Join-Path $DiagRoot ([DateTime]::Now.ToString('yyyyMMdd-HHmmss'))
        New-Item -ItemType Directory -Path $sessionDir -Force | Out-Null
        try { Start-Monitor $sessionDir }
        finally { Invoke-Collect $sessionDir }
    }
}
