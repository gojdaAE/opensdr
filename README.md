# OpenSDR

Нативный кроссплатформенный веб-приёмник (**Windows x64** и **Linux x86_64**) с программным DDC-движком, прямой поддержкой **SDRplay**, **RX-888 MkII**, **RTL-SDR** и **TCP IQ**, рассчитанный на **100+ одновременных пользователей** на обычном ПК.

![OpenSDR Web UI](docs/screenshot.jpg)

---

## Возможности

- **Высокая производительность (до 128 пользователей):** общий по-зумовый FFT (`z0..z8`) и частотный Zoom-DDC (`z9..z14`) на **2048 px** без сжатия и дублей строк при **35 FPS** — нагрузка на Ryzen 5 5600 при 100 пользователях составляет ~20–25%.
- **Прямая работа с железом без промежуточных серверов:**
  - **SDRplay / MSI.SDR** (API v3, до `10 MSPS`, ручной IFGR/LNA с жёсткой блокировкой гейна или AGC, выбор антенны, Notch, Bias-T).
  - **RX-888 MkII** (USB 3.0, до `64 MSPS`, весь КВ `0–32 МГц` сразу, автозагрузка `SDDC_FX3.img`, DAT-31 аттенюатор, VGA, PGA, Dither, Randomizer).
  - **RTL-SDR** (до `3.2 MSPS`, Blog V3 Direct Sampling / Blog V4, смещение частоты для конвертеров `RTLSDR_OFFSET`, Bias-T).
  - **TCP IQ** (`cf32` / `cs16`) для подключения из GNU Radio / SoapySDR + встроенная RF-песочница при отсутствии USB-железа.
- **Современный интерфейс:** 10 тем оформления, HiDPI-шкала частот с цветной полосой диапазонов, быстрые `35 Hz` **Spec RF / Spec AF**, отзывчивый S-метр и **live-сдвиг центральной частоты (RF CF)** прямо из клиента без перезапуска.
- **Встроенные инструменты:** QSB-устойчивый **CW Decoder** и **CW Skimmer** с поддержкой кириллицы, клиентский и фоновый 24/7 админский **SNR-логгер** с графиком полки шума и маркерами рассвета/заката (по городу или координатам), FT8, WSPR, FAX, NAVTEX, SSTV, DRM и др.
- **Веб-админка и автообновление:** полная настройка железа в `/admin → SDR` и обновление до последнего релиза с GitHub в `/admin → Update`.

---

## Поддерживаемые платформы

| ОС | Архитектура | Статус |
| --- | --- | --- |
| **Windows 10 / 11** | `x64` (64-bit) | Готовый архив `OpenSDR-win64.zip` в [Releases](https://github.com/gojdaAE/opensdr/releases) |
| **Linux** (Ubuntu 22.04+, Debian 12+, Mint, Arch, Fedora и др.) | `x86_64` (`GLIBC >= 2.35`) | Готовый архив `OpenSDR-linux-x86_64.tar.gz` в [Releases](https://github.com/gojdaAE/opensdr/releases) |
| **Linux ARM64** (Raspberry Pi 4/5, Orange Pi) | `aarch64` | Сборка из исходников (`linux/build_linux.sh`) |
| **Windows 32-bit (x86)** | `x86` | **Не поддерживается** (ограничение 2 ГБ ОЗУ на процесс и отсутствие актуальных 32-bit драйверов SDRplay API v3 / FX3) |

---

## Установка на Windows (x64)

### 1. Распаковка
Скачай **`OpenSDR-win64.zip`** из раздела [Releases](https://github.com/gojdaAE/opensdr/releases) и распакуй в папку **без кириллицы и пробелов** (например, `C:\OpenSDR\`).

### 2. Установка драйвера (выбери свой приёмник)

<details open>
<summary><b>SDRplay (RSP1 / RSP1A / RSP1B / RSP2 / RSPduo / RSPdx / клоны MSI.SDR)</b></summary>

1. Скачай и установи официальный **SDRplay API v3 (64-bit)** с [sdrplay.com/api](https://www.sdrplay.com/api/).
2. Убедись, что файл `C:\Program Files\SDRplay\API\x64\sdrplay_api.dll` существует и служба **SDRplay API Service** запущена (`services.msc`).
3. Подключи приёмник. Никаких Zadig и дополнительных библиотек не требуется.

</details>

<details>
<summary><b>RX-888 / RX-888 MkII</b></summary>

Прошивка `SDDC_FX3.img` и `libusb-1.0.dll` уже лежат в архиве.
1. Подключи приёмник **строго в синий порт USB 3.0**.
2. Скачай [Zadig](https://zadig.akeo.ie/), включи меню `Options → List All Devices`.
3. Найди **Cypress FX3 / WestBridge** (`USB ID: 04B4 00F3`) и установи драйвер **WinUSB**.
4. Запусти `run_opensdr.bat` — OpenSDR загрузит прошивку `SDDC_FX3.img` в ОЗУ приёмника, после чего USB ID сменится на **`04B4 00F1`**.
5. Если при первом старте поток не пошёл — снова открой Zadig, выбери устройство **`04B4 00F1`** (`RX888`) и также поставь на него **WinUSB**, затем перезапусти сервер.

</details>

<details>
<summary><b>RTL-SDR (Blog V3 / V4 / R820T2 / R828D)</b></summary>

Библиотеки `rtlsdr.dll` и `libusb-1.0.dll` уже лежат в архиве.
1. Подключи донгл, открой [Zadig](https://zadig.akeo.ie/) → `Options → List All Devices`.
2. Выбери **`Bulk-In, Interface (Interface 0)`** (`USB ID: 0BDA 2838` или `0BDA 2832`) и установи драйвер **WinUSB**.
3. Для приёма КВ на **RTL-SDR Blog V3** в `/admin → SDR` выбери `Direct Sampling = Q-branch (2)`. Для **Blog V4** оставь `0` (встроенный апконвертер работает автоматически).

</details>

### 3. Запуск и первичная настройка
1. Запусти **`run_opensdr.bat`**.
2. Открой в браузере:
   - Приёмник: `http://127.0.0.1:8073/`
   - Админка: `http://127.0.0.1:8073/admin`
3. В `/admin` зайди во вкладку **SDR**, выбери источник (`auto`, `sdrplay`, `rx888`, `rtlsdr`, `tcp`), частоту и полосу → нажми **Save & Restart**.
4. Если открываешь доступ из интернета — пробрось TCP-порт `8073` и **обязательно задай пароль администратора** во вкладке **Security**.

---

## Установка на Linux (x86_64)

Инструкция для **Ubuntu 22.04 / 24.04**, **Debian 12+**, **Linux Mint** (на других дистрибутивах пакеты ставятся аналогично через `pacman` / `dnf`).

### 1. Скачивание и распаковка
```bash
mkdir -p ~/opensdr && cd ~/opensdr
wget https://github.com/gojdaAE/opensdr/releases/latest/download/OpenSDR-linux-x86_64.tar.gz
tar -xzf OpenSDR-linux-x86_64.tar.gz
```

### 2. Базовые системные библиотеки
```bash
sudo apt-get update
sudo apt-get install -y libfftw3-single3 libcurl4 libfdk-aac2 zlib1g libusb-1.0-0
```

### 3. Права USB без `root` (обязательно для любого USB SDR)
```bash
sudo cp 99-opensdr.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules
sudo udevadm trigger
sudo usermod -aG plugdev "$USER"
```
Переподключи USB-приёмник (или перелогинься, чтобы применилась группа `plugdev`).

### 4. Драйвер под конкретный приёмник

<details open>
<summary><b>SDRplay / MSI.SDR на Linux</b></summary>

OpenSDR загружает `libsdrplay_api.so.3` напрямую — **никаких SoapySDR, скриптов сборки и сторонних обвязок не нужно**. Достаточно одного официального инсталлятора SDRplay:

1. Скачай официальный Linux-инсталлятор **SDRplay API v3** (`SDRplay_RSP_API-Linux-3.x.run`) со страницы [sdrplay.com/api](https://www.sdrplay.com/api/) (выбери `Linux` → `x86_64`).
2. Запусти установку (она сама поставит `libsdrplay_api.so.3`, udev-правила и системный сервис `sdrplay`):
   ```bash
   chmod +x SDRplay_RSP_API-Linux-*.run
   sudo ./SDRplay_RSP_API-Linux-*.run
   sudo ldconfig
   ```
3. Проверь, что сервис SDRplay работает:
   ```bash
   sudo systemctl status sdrplay
   ```
   *(Если сервис завис после переподключения USB: `sudo systemctl restart sdrplay`.)*

</details>

<details>
<summary><b>RX-888 / RX-888 MkII на Linux</b></summary>

Дополнительные драйверы **не требуются** — достаточно `libusb-1.0-0` и `99-opensdr.rules` (из шагов 2–3).
1. Подключи приёмник в порт **USB 3.0**.
2. Проверь видимость в системе:
   ```bash
   lsusb | grep -i 04b4
   ```
   Должно быть видно устройство `04b4:00f3` (загрузчик FX3) или `04b4:00f1` (уже с загруженной прошивкой `SDDC_FX3.img`).
3. Для стабильных `64 MSPS` рекомендуется увеличить USBFS-буфер ядра (если есть пропуски):
   ```bash
   echo 0 | sudo tee /sys/module/usbcore/parameters/usbfs_memory_mb
   ```

</details>

<details>
<summary><b>RTL-SDR на Linux</b></summary>

1. Установи библиотеку `librtlsdr0`:
   ```bash
   sudo apt-get install -y librtlsdr0
   ```
2. Отключи встроенный DVB-TV драйвер ядра, иначе он займёт донгл раньше OpenSDR:
   ```bash
   echo -e "blacklist dvb_usb_rtl28xxu\nblacklist rtl2832\nblacklist rtl2830" | sudo tee /etc/modprobe.d/blacklist-rtlsdr.conf
   sudo modprobe -r dvb_usb_rtl28xxu 2>/dev/null || true
   ```
3. Переподключи донгл.

</details>

### 5. Запуск и автозапуск (`systemd`)
Тестовый запуск в терминале:
```bash
chmod +x run_opensdr.sh websdr.bin
./run_opensdr.sh
```
После запуска открой `http://<IP-сервера>:8073/` и `http://<IP-сервера>:8073/admin` → вкладка **SDR**.

Для постоянной работы в фоне как системный сервис (перенеси папку в `/opt/opensdr`):
```bash
sudo mv ~/opensdr /opt/opensdr
sudo cp /opt/opensdr/opensdr.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now opensdr
sudo journalctl -u opensdr -f
```

---

## Основные настройки (`opensdr.conf`)

Редактируются через `/admin → SDR` или вручную в `opensdr.conf`:

| Параметр | По умолчанию | Описание |
| --- | --- | --- |
| `WEBSDR_HARNESS_PORT` | `8073` | Порт HTTP / WebSocket |
| `SOFT_IQ_SRC` | `auto` | `auto` (SDRplay → RX-888 → RTL-SDR → TCP → Synth), `sdrplay`, `rx888`, `rtlsdr`, `tcp`, `synth` |
| `SOFT_IQ_CF` / `SOFT_IQ_SR` | `8000000` / `10000000` | Центральная частота и Sample Rate в Гц (CF также можно двигать налету из клиента) |
| `SOFT_IQ_RX_CHANS` / `SOFT_IQ_WF_CHANS` | `100` / `100` | Лимит одновременных аудио и водопадов (до `128`) |
| `SOFT_WF_WIN` | `bh` | Окно ВФ: `bh` (Exact Blackman, `-68 дБ`), `bh4` (4-term BH, `-92 дБ`), `hann` |
| `SDRPLAY_AGC` / `SDRPLAY_IF_GR` / `SDRPLAY_LNA` | `1` / `32` / `0` | АРУ (`1`/`0`), ручной IFGR (`20..59 дБ`) и LNA (`0` = макс. усиление) |
| `SDRPLAY_USB` / `SDRPLAY_ANT` | `bulk` / `A` | Режим USB (`bulk` рекомендуется для 6–10 MSPS) и антенный порт (`A`/`B`/`C`/`HiZ`) |
| `RX888_SR` / `RX888_ATT` / `RX888_GAIN` | `64000000` / `0` / `10` | RX-888 MkII: частота АЦП (`64M`/`64.8M`/`32M`), DAT-31 (`0..31.5 дБ`), VGA (`-11..34 дБ`) |
| `RTLSDR_GAIN` / `RTLSDR_DIRECT` / `RTLSDR_OFFSET` | `auto` / `0` / `0` | Усиление, Direct Sampling (`2` = Q-branch для КВ V3), оффсет конвертера в Гц (напр. `-125000000`) |
| `SOFT_IQ_PORT` / `SOFT_IQ_FMT` | `5000` / `cf32` | TCP-порт сырого IQ (`cf32` / `cs16`, `0` = выключен) |

---

## Сборка из исходников

### Windows x64 (MSYS2 UCRT64)
```bash
pacman -S --needed \
  mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-fftw mingw-w64-ucrt-x86_64-curl mingw-w64-ucrt-x86_64-fdk-aac \
  mingw-w64-ucrt-x86_64-zlib mingw-w64-ucrt-x86_64-libconfig mingw-w64-ucrt-x86_64-sqlite3 \
  mingw-w64-ucrt-x86_64-openssl mingw-w64-ucrt-x86_64-pkgconf perl
```
```powershell
$env:PATH = "C:\msys64\ucrt64\bin;C:\msys64\usr\bin;" + $env:PATH
cmake -S . -B build-win -G Ninja -DNATIVE_HARNESS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-win --target websdr.bin --parallel
powershell -ExecutionPolicy Bypass -File .\win32\build_release.ps1
```

### Linux (`x86_64` / `aarch64`)
```bash
chmod +x linux/install_deps.sh linux/build_linux.sh linux/run_opensdr.sh
./linux/install_deps.sh
./linux/build_linux.sh
```

---

## Лицензия

Основано на открытом проекте [RaspSDR/server](https://github.com/RaspSDR/server) (Web-888 / KiwiSDR). См. [_LICENSE](_LICENSE) и [_COPYRIGHT](_COPYRIGHT).
