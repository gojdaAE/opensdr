# OpenSDR (Native Multi-User WebSDR Server)

Нативный кроссплатформенный (**Windows x64** и **Linux x86_64 / ARM64**) веб-приёмник с программным SDR-движком (DDC), прямой поддержкой **RX-888 MkII**, **SDRplay API v3**, **RTL-SDR** (не проверено на реальном железе), приёмом сырого IQ по **TCP** (GNU Radio / SoapySDR) и общим FFT-водопадом на **100+ одновременных пользователей**.

Репозиторий проекта: [github.com/gojdaAE/opensdr](https://github.com/gojdaAE/opensdr)

Кратко: взяты исходники [RaspSDR/server](https://github.com/RaspSDR/server), снято ограничение WF_FPS_MAX, исправлены проблемы рендера WF, исправлен режим Audio FFT, исправлена проблема попадания в полосу тех сигналов, которых там быть не должно. Водопад переделан так, что он генерируется не под каждого юзера, а в общем и для всех, что позволило почти полностью снять ограничение на количество юзеров, на данный момент поддерживается до 128 юзеров. (За глаза любому вебсдру?). Сделан порт под win64. Вырезана консоль, подправлен фронтенд.



## Основные возможности

- **Нативный Windows x64 (`websdr.exe`) и Linux (`websdr.bin`, x86_64 / ARM64)**.
- **Прямой RX-888 MkII USB 3.0 мост (`SDDC_FX3.img` + `libusb-1.0.dll` в комплекте)** — автоматическая загрузка прошивки FX3 в RAM (`04b4:00f3 → 04b4:00f1`), полный КВ-диапазон **0–32 МГц** (`64 MSPS` / `64.8 MSPS` / `32 MSPS`), DAT-31 аттенюатор `0..31.5 дБ`, AD8370 VGA, PGA, Dither, Randomizer, HF Bias-T.
- **Прямой SDRplay API v3 мост** — до `10 MSPS`, ручной IFGR/LNA или AGC, выбор антенны, MW/FM & DAB Notch, Bias-T, PPM.
- **Прямой RTL-SDR мост (`rtlsdr.dll` в комплекте)** — до `3.2 MSPS` (`2.048` / `2.4 MSPS` оптимально), ручное/авто усиление, Direct Sampling (`Q-branch` для КВ на Blog V3; `0` для Blog V4), RTL AGC, PPM, Bias-T.
- **TCP IQ вход** (`cf32` / `cs16`, `48 kSPS .. 10 MSPS`) — подключение из GNU Radio, SoapySDR или любого IQ-стримера + встроенная RF-песочница при отсутствии железа.
- **Общий по-зумовый FFT водопада (`SOFT_WF_PYRAMID=1`)** — отдельный точный Blackman-Harris (`-92 дБ`) FFT на каждый активный зум `z0..z13`, выдерживает **100+ пользователей с водопадами при ~20–25% загрузки Ryzen 5 5600**.
- **Web-управление железом** — вкладка **SDR** прямо в `/admin` (редактирует `opensdr.conf`, пресеты, сохранение и автоматический перезапуск сервера).
- **Обновлённый фронтенд и 10 тем оформления** — `Midnight`, `Obsidian OLED`, `Phosphor Green`, `Ember`, `Nord`, `Dracula`, `Synthwave`, `Cloud`, `Daylight`, `Classic`.

---

## Быстрый старт (Windows x64)

1. Скачай и распакуй архив **`OpenSDR-win64.zip`** из раздела **Releases** в папку без кириллицы в пути (например, `C:\OpenSDR\`).
2. **Подготовка драйвера (по твоему железу):**
   - **RX-888 MkII:** `SDDC_FX3.img` и `libusb-1.0.dll` уже лежат в архиве! Подключи приёмник в **синий USB 3.0** порт и поставь драйвер **WinUSB** через [Zadig](https://zadig.akeo.ie/) на устройство Cypress FX3 (`04B4:00F3` и после первой загрузки на `04B4:00F1`).
   - **RTL-SDR:** библиотеки `rtlsdr.dll` и `libusb-1.0.dll` уже лежат в архиве! Убедись только, что на донгл поставлен драйвер **WinUSB** через [Zadig](https://zadig.akeo.ie/).
   - **SDRplay / MSI.SDR:** установи официальный **SDRplay API v3** (64-bit) — нужна библиотека `C:\Program Files\SDRplay\API\x64\sdrplay_api.dll` и служба `SDRplay API Service`.
   - **Без USB-железа:** сервер сам поднимется в режиме TCP IQ / встроенной песочницы.
3. Запусти **`run_opensdr.bat`**.
4. Открой в браузере:
   - Приёмник: `http://127.0.0.1:8073/`
   - Админка: `http://127.0.0.1:8073/admin`
5. В `/admin` открой вкладку **SDR**:
   - Выбери источник IQ (`auto`, `sdrplay`, `rtlsdr`, `tcp`, `synth`), центральную частоту и полосу (или нажми готовый пресет).
   - Нажми **Save & Restart** — сервер сам перечитает `opensdr.conf` и перезапустится.

> **Если открываешь приёмник в интернет:** пробрось TCP-порт `8073` и обязательно установи пароль администратора во вкладке **Security** в `/admin`.

---

## Быстрый старт (Linux x86_64 / ARM64)

1. Распакуй **`OpenSDR-linux-x86_64.tar.gz`** из раздела **Releases** (например, в `/opt/opensdr` или `~/opensdr`):
   ```bash
   mkdir -p ~/opensdr && tar -xzf OpenSDR-linux-x86_64.tar.gz -C ~/opensdr
   cd ~/opensdr
   ```
2. Установи системные runtime-библиотеки (Ubuntu / Debian / Raspberry Pi OS):
   ```bash
   sudo apt-get update
   sudo apt-get install -y libfftw3-single3 libcurl4 libfdk-aac2 zlib1g libusb-1.0-0 librtlsdr0
   ```
   - **SDRplay / MSI.SDR:** дополнительно установи официальный Linux-инсталлятор **SDRplay API v3** (ставит `libsdrplay_api.so.3` и сервис `sdrplay`).
   - **Права USB без root (`udev`):**
     ```bash
     sudo cp 99-opensdr.rules /etc/udev/rules.d/
     sudo udevadm control --reload-rules && sudo udevadm trigger
     ```
     *(Для RTL-SDR также при необходимости добавь `blacklist dvb_usb_rtl28xxu` в `/etc/modprobe.d/blacklist-rtlsdr.conf`.)*
3. Запусти сервер:
   ```bash
   ./run_opensdr.sh
   ```
4. Открой `http://127.0.0.1:8073/` и `http://127.0.0.1:8073/admin` → вкладка **SDR**.
5. *(Опционально)* Автозапуск через **systemd**:
   ```bash
   sudo cp opensdr.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now opensdr
   ```

---

## Основные параметры (`opensdr.conf`)

Все параметры доступны в `/admin` → вкладка **SDR**, либо вручную в `opensdr.conf`:

| Параметр | По умолчанию | Описание |
| --- | --- | --- |
| `WEBSDR_HARNESS_PORT` | `8073` | Порт HTTP / WebSocket |
| `SOFT_IQ_SRC` | `auto` | `auto` (SDRplay → RX-888 MkII → RTL-SDR → TCP → Synth), `rx888`, `sdrplay`, `rtlsdr`, `tcp`, `synth` |
| `SOFT_IQ_BAND` | `auto` | Режим шкалы частот: `auto` (авто по `SOFT_IQ_CF`), `hf` (`0..30.72 МГц`), `vhf` (`30..300 МГц`), `uhf` (`300..1700 МГц`) |
| `RX888_SR` / `RX888_ATT` / `RX888_GAIN` | `64000000` / `0` / `10` | RX-888 MkII: частота АЦП (`64M`/`64.8M`/`32M`), DAT-31 (`0..31.5 дБ`), AD8370 VGA (`-11..34 дБ`) |
| `RX888_PGA` / `RX888_DITHER` / `RX888_RAND` | `1` / `1` / `1` | RX-888 MkII: PGA, LTC2208 dither и randomizer (`0`/`1`), `RX888_BIAS_HF=0` |
| `SOFT_IQ_CF` | `8000000` | Центральная частота в Гц (например `8000000` = 8 МГц) |
| `SOFT_IQ_SR` | `10000000` | Дискретизация в Гц (SDRplay: до 10M; RTL-SDR: до 3.2M, авто-кламп до `2.4M`) |
| `SOFT_IQ_RX_CHANS` / `SOFT_IQ_WF_CHANS` | `100` / `100` | Макс. слотов аудио и водопадов (до `128`) |
| `SOFT_WF_PYRAMID` | `1` | `1` = общий по-зумовый FFT (рекомендуется), `0` = legacy per-user DDC |
| `SOFT_WF_WIN` | `bh` | Оконная функция ВФ: `bh` (Blackman-Harris), `blackman`, `hann` |
| `SDRPLAY_AGC` / `SDRPLAY_USB` / `SDRPLAY_IF_GR` / `SDRPLAY_LNA` | `1` / `bulk` / `32` / `0` | Драйверное АРУ (вкл. по умолчанию), USB-режим и ручное усиление SDRplay |
| `RTLSDR_INDEX` / `RTLSDR_GAIN` / `RTLSDR_DIRECT` | `0` / `auto` / `0` | Индекс, усиление (`auto` или дБ) и Direct Sampling (`2` = Q-branch для КВ на V3) |
| `RTLSDR_AGC` / `RTLSDR_PPM` / `RTLSDR_BIAST` | `0` / `0` / `0` | RTL2832U AGC, коррекция ppm и Bias-T 4.5V |
| `SOFT_IQ_PORT` / `SOFT_IQ_FMT` | `5000` / `cf32` | TCP-порт приёма сырого IQ (`cf32` или `cs16`) |

---

## Сборка из исходников (MSYS2 UCRT64)

### 1. Установка зависимостей в MSYS2 UCRT64
```bash
pacman -S --needed \
  mingw-w64-ucrt-x86_64-gcc \
  mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-fftw \
  mingw-w64-ucrt-x86_64-curl \
  mingw-w64-ucrt-x86_64-fdk-aac \
  mingw-w64-ucrt-x86_64-zlib \
  mingw-w64-ucrt-x86_64-pkgconf
```

### 2. Конфигурация и сборка (PowerShell)
```powershell
$env:PATH = "C:\msys64\ucrt64\bin;C:\msys64\usr\bin;" + $env:PATH
cmake -S . -B build-win -G Ninja -DNATIVE_HARNESS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-win --parallel
```

### 3. Упаковка чистого релиза `OpenSDR-win64.zip`
```powershell
powershell -ExecutionPolicy Bypass -File .\win32\build_release.ps1
```

---

## Сборка из исходников (Linux x86_64 / ARM64)

```bash
chmod +x linux/install_deps.sh linux/build_linux.sh linux/run_opensdr.sh
./linux/install_deps.sh
./linux/build_linux.sh
```

Скрипт соберёт `websdr.bin` (и `acarsdec`), проверит наличие `/usr/local/include/sdrplay_api.h` для нативной поддержки SDRplay API v3 и упакует готовый архив `OpenSDR-linux-<arch>.tar.gz`.

---

## Базовый проект и лицензия

Основано на открытом проекте [RaspSDR/server](https://github.com/RaspSDR/server) (Web-888 / KiwiSDR). См. [_LICENSE](_LICENSE) и [_COPYRIGHT](_COPYRIGHT).

