@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"

set TX=%~dp0pluto_pocsag_tx.exe
set URI=usb:
set FREQ=150725000
set CAPCODE=0103858
set MSG=1234567890

if not exist "%TX%" (
  echo Cannot find "%TX%"
  pause
  exit /b 1
)

echo BP Pluto max-power test
echo.
echo URI=%URI%
echo FREQ=%FREQ%
echo CAPCODE=%CAPCODE%
echo MESSAGE=%MSG%
echo Power: --gain 0 --amplitude 28000
echo.
echo Make sure attenuator / dummy load / shielding is connected.
set /p GO=Type YES to start: 
if /i not "%GO%"=="YES" (
  echo Canceled.
  pause
  exit /b 0
)

echo.
echo ==== Pluto scan ====
iio_info -s
echo.
echo ==== Pluto detail, key lines ====
iio_info -u %URI% | findstr /i "hw_model hw_serial fw_version uri TX_LO frequency hardwaregain sampling_frequency cf-ad9361-dds-core-lpc"

echo.
echo ==== Continuous test tone: +10 kHz, 10 seconds ====
echo Watch spectrum around 150.735 MHz. It should stay on for about 10 seconds.
"%TX%" --uri %URI% --freq %FREQ% --gain 0 --sample-rate 1000000 --rf-bandwidth 200000 --amplitude 28000 --buffer-samples 0 --hold-ms 10000 --test-tone 10000
echo.
set /p R=Press Enter to continue to POCSAG tests, or type q to stop: 
if /i "%R%"=="q" exit /b 0

echo.
echo ==== Baseline POCSAG 1200 func3 dev4500 normal ====
"%TX%" --uri %URI% --freq %FREQ% --capcode %CAPCODE% --baud 1200 --function 3 --repeat 1 --gain 0 --deviation 4500 --sample-rate 1000000 --rf-bandwidth 200000 --amplitude 28000 --start-mode ascii --buffer-samples 0 --hold-ms 5000 --message "%MSG%"
echo.
set /p R=Observe pager. Press Enter to continue, or q to stop: 
if /i "%R%"=="q" exit /b 0

echo.
echo ==== Baseline inverted ====
"%TX%" --uri %URI% --freq %FREQ% --capcode %CAPCODE% --baud 1200 --function 3 --repeat 1 --gain 0 --deviation 4500 --sample-rate 1000000 --rf-bandwidth 200000 --amplitude 28000 --start-mode ascii --buffer-samples 0 --hold-ms 5000 --invert --message "%MSG%"
echo.
set /p R=Observe pager. Press Enter to continue, or q to stop: 
if /i "%R%"=="q" exit /b 0

for %%D in (2500 3500 4500 6000) do (
  echo.
  echo ==== Deviation %%D normal ====
  "%TX%" --uri %URI% --freq %FREQ% --capcode %CAPCODE% --baud 1200 --function 3 --repeat 1 --gain 0 --deviation %%D --sample-rate 1000000 --rf-bandwidth 200000 --amplitude 28000 --start-mode ascii --buffer-samples 0 --hold-ms 5000 --message "%MSG%"
  echo.
  set /p R=Observe pager. Press Enter to continue, or q to stop: 
  if /i "!R!"=="q" exit /b 0
)

for %%F in (0 1 2 3) do (
  echo.
  echo ==== Function %%F ====
  "%TX%" --uri %URI% --freq %FREQ% --capcode %CAPCODE% --baud 1200 --function %%F --repeat 1 --gain 0 --deviation 4500 --sample-rate 1000000 --rf-bandwidth 200000 --amplitude 28000 --start-mode ascii --buffer-samples 0 --hold-ms 5000 --message "%MSG%"
  echo.
  set /p R=Observe pager. Press Enter to continue, or q to stop: 
  if /i "!R!"=="q" exit /b 0
)

for %%B in (512 1200 2400) do (
  echo.
  echo ==== Baud %%B ====
  "%TX%" --uri %URI% --freq %FREQ% --capcode %CAPCODE% --baud %%B --function 3 --repeat 1 --gain 0 --deviation 4500 --sample-rate 1000000 --rf-bandwidth 200000 --amplitude 28000 --start-mode ascii --buffer-samples 0 --hold-ms 5000 --message "%MSG%"
  echo.
  set /p R=Observe pager. Press Enter to continue, or q to stop: 
  if /i "!R!"=="q" exit /b 0
)

echo.
echo Done.
echo If the test tone is not continuous, the issue is Pluto/libiio/USB streaming.
echo If the tone is continuous but pager never reacts, check frequency, capcode, baud, or RF path.
pause
