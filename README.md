# СВО-888 (Native Windows WebSDR Server)

Нативный 64-битный Windows-порт веб-приёмника на базе `RaspSDR / Web-888` с программным Soft-FPGA, прямой поддержкой **SDRplay API v3** (RSP1 / MSI.SDR / RSP1A / RSPdx), приёмом сырого IQ по **TCP** (GNU Radio / SoapySDR) и общим по-зумовым FFT-водопадом на **100+ одновременных пользователей**.

## Основные возможности

- **Нативный Windows x64 (`websdr.exe`)** — не требует WSL, виртуальных машин и Linux-окружения.
- **Прямой SDRplay API v3 мост** — до `10 MSPS` (BULK USB, 0 дропов), ручной IFGR/LNA или AGC, выбор антенны, MW/FM & DAB Notch, Bias-T, PPM.
- **TCP IQ вход** (`cf32` / `cs16`, `48 kSPS .. 10 MSPS`) — подключение из GNU Radio, SoapySDR или любого IQ-стримера + встроенная RF-песочница при отсутствии железа.
- **Общий по-зумовый FFT водопада (`SOFT_WF_PYRAMID=1`)** — отдельный точный Blackman-Harris (`-92 дБ`) FFT на каждый активный зум `z0..z13`, выдерживает **100+ пользователей с водопадами при ~20–25% загрузки Ryzen 5 5600**.
- **Web-управление железом** — вкладка **SDR** прямо в `/admin` (редактирует `svo888.conf`, пресеты, сохранение и автоматический перезапуск сервера).
- **Обновлённый фронтенд и 10 тем оформления** — `Midnight`, `Obsidian OLED`, `Phosphor Green`, `Ember`, `Nord`, `Dracula`, `Synthwave`, `Cloud`, `Daylight`, `Classic`.

---

## Быстрый старт (Windows x64)

1. Скачай и распакуй архив **`SVO-888-win64.zip`** из раздела **Releases** в папку без кириллицы в пути (например, `C:\SVO-888\`).
2. *(Опционально, для SDRplay / MSI.SDR)* Установи официальный **SDRplay API v3** (64-bit) с сайта SDRplay — нужна библиотека `C:\Program Files\SDRplay\API\x64\sdrplay_api.dll` и запущенная служба `SDRplay API Service`. Без SDRplay сервер автоматически запустится в режиме TCP IQ / встроенной песочницы.
3. Запусти **`run_svo888.bat`**.
4. Открой в браузере:
   - Приёмник: `http://127.0.0.1:8073/`
   - Админка: `http://127.0.0.1:8073/admin`
5. В `/admin` открой вкладку **SDR**:
   - Выбери источник IQ (`auto`, `sdrplay`, `tcp`, `synth`), центральную частоту и полосу (или нажми готовый пресет).
   - Нажми **Save & Restart** — сервер сам перечитает `svo888.conf` и перезапустится.

> **Если открываешь приёмник в интернет:** пробрось TCP-порт `8073` и обязательно установи пароль администратора во вкладке **Security** в `/admin`.

---

## Настройка параметров (`svo888.conf`)

Все параметры доступны в `/admin` → вкладка **SDR**, либо вручную в `svo888.conf`:

| Параметр | По умолчанию | Описание |
| --- | --- | --- |
| `WEBSDR_HARNESS_PORT` | `8073` | Порт HTTP / WebSocket |
| `SOFT_IQ_SRC` | `auto` | `auto` (SDRplay → TCP → Synth), `sdrplay`, `tcp`, `synth` |
| `SOFT_IQ_CF` | `8000000` | Центральная частота в Гц (например `8000000` = 8 МГц) |
| `SOFT_IQ_SR` | `10000000` | Частота дискретизации в Гц (`48000` .. `10000000`) |
| `SOFT_IQ_RX_CHANS` / `SOFT_IQ_WF_CHANS` | `100` / `100` | Макс. слотов аудио и водопадов (до `128`) |
| `SOFT_WF_PYRAMID` | `1` | `1` = общий по-зумовый FFT (рекомендуется), `0` = legacy per-user DDC |
| `SOFT_WF_WIN` | `bh` | Оконная функция ВФ: `bh` (Blackman-Harris), `blackman`, `hann` |
| `SOFT_WF_FFT_THREADS` | `3` | Потоки FFTW для глубоких зумов (`1..6`) |
| `SDRPLAY_USB` | `bulk` | Режим USB (`bulk` стабилен на 10 MSPS; `isoch` — legacy) |
| `SDRPLAY_IF_GR` / `SDRPLAY_LNA` | `32` / `0` | Ручное ослабление IF (`20..59 дБ`) и LNA state |
| `SDRPLAY_AGC` | `0` | `0` = ручной режим (ровная полка ВФ), `1` = аппаратная AGC |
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

### 3. Упаковка чистого релиза `SVO-888-win64.zip`
```powershell
powershell -ExecutionPolicy Bypass -File .\win32\build_release.ps1
```

---

## Базовый проект и лицензия

Основано на открытом проекте [RaspSDR/server](https://github.com/RaspSDR/server) (Web-888 / KiwiSDR). См. [_LICENSE](_LICENSE) и [_COPYRIGHT](_COPYRIGHT).
