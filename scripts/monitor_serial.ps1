<#
.SYNOPSIS
    Lee la salida del puerto serie del reloj ESP32-S3 durante los segundos indicados.
.DESCRIPTION
    Permite inspeccionar logs de arranque o mensajes de depuración sin bloquear el puerto permanentemente.
#>

param(
    [string]$Port = "COM5",
    [int]$Baud = 115200,
    [int]$DurationSeconds = 5,
    [switch]$ResetDevice,
    [switch]$SyncTime
)

try {
    $serial = New-Object System.IO.Ports.SerialPort $Port, $Baud, None, 8, one
    $serial.ReadTimeout = 1000
    $serial.Open()

    if ($ResetDevice) {
        Write-Host "[INFO] Reiniciando placa via RTS..." -ForegroundColor Cyan
        $serial.RtsEnable = $true
        Start-Sleep -Milliseconds 100
        $serial.RtsEnable = $false
        $serial.DtrEnable = $false
    }

    Write-Host "[INFO] Escuchando $Port a $Baud baudios durante $DurationSeconds segundos..." -ForegroundColor Green
    if ($SyncTime) {
        # Esperar un informe de la aplicación por si el puerto acaba de reiniciar la placa.
        $serial.DiscardInBuffer()
        $serial.WriteLine("i")
        $deadline = (Get-Date).AddSeconds(10)
        $ready = $false
        while ((Get-Date) -lt $deadline) {
            try { $line = $serial.ReadLine() } catch [TimeoutException] { continue }
            if ($line -match '\[RELOJ\]') { $ready = $true; break }
        }
        if (-not $ready) { throw "El reloj no respondio al diagnostico." }
        $serial.DiscardInBuffer()
        $stamp = Get-Date -Format 'yyyy-MM-dd HH:mm:ss'
        $serial.WriteLine("T$stamp")
        $ack = $false
        $verified = $false
        $deadline = (Get-Date).AddSeconds(10)
        while ((Get-Date) -lt $deadline) {
            try { $line = $serial.ReadLine() } catch [TimeoutException] { continue }
            if ($line.Contains("[TIME_SYNC]") -and $line.Contains($stamp)) { $ack = $true }
            if ($ack -and $line -match '\[RELOJ\] (\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})') {
                $rtc = [datetime]::ParseExact($Matches[1], 'yyyy-MM-dd HH:mm:ss', [cultureinfo]::InvariantCulture)
                if ([math]::Abs(((Get-Date) - $rtc).TotalSeconds) -lt 3) {
                    Write-Host "[OK] Hora leida del reloj: $($Matches[1])"
                    $verified = $true
                    break
                }
            }
        }
        if (-not $verified) { throw "No se pudo confirmar la hora leida del reloj." }
    } else {
        $serial.WriteLine("i")
    }
    $endTime = (Get-Date).AddSeconds($DurationSeconds)
    while ((Get-Date) -lt $endTime) {
        if ($serial.BytesToRead -gt 0) {
            Write-Host -NoNewline $serial.ReadExisting()
        }
        Start-Sleep -Milliseconds 50
    }
    Write-Host "`n------------------------------------------------------------"
} finally {
    if ($serial) { $serial.Dispose() }
}
