# Wi-Fi в демо ESP-IDF через NaWFstore · 16.11.2026

Сетевые демо `minimal`, `showcase`, `touch_lcd7`, `c6_lcd147`, `sse` и
`compact/esp` получают NaWFstore через ESP-IDF Component Manager. Во всех
манифестах закреплён [коммит 3be125b](https://github.com/NaBrIks/NaWFstore/commit/3be125baaaae60da5f29b65079ab7f1a3674b80e).
Сборка демо использует C++20. Исходники библиотечного ядра NaWServer и проекты
RP2350, Linux и Windows не требуют NaWFstore.

## Профили и запуск

- Демо читают формат `NWF1` из ключей `cfg0` / `cfg1` namespace `nawfstore`
  раздела `nvs`. `NAWFSTORE_MAX_PROFILES=5` ограничивает добавление сетей.
  Сохранённые наборы до восьми профилей читаются тем же форматом.
- Демо запускают станцию с неограниченным сеансом и собственным циклом
  повторов NaWFstore. Флаги запуска и таймер, сохранённые приложением MAIN,
  при запуске демо не применяются. Настройки MAIN при этом не перезаписываются.
  События готовности IP по-прежнему приходят через ESP-IDF.
- Для первичного заполнения можно использовать существующий игнорируемый
  `wifi_secret.hpp`. Заголовок необязателен. Данные из него используются
  при отсутствии записи профилей. Намеренно пустая сохранённая конфигурация
  имеет приоритет над заголовком. Скрипт `compact/esp/Build.ps1` принимает
  необязательный `-WifiHeader`.
- LCD7 перезагружается после 20 секунд без IP при запущенном NaWFstore.
  Отсчёт начинается при запуске менеджера и после потери связи. Повторные
  разрывы его не продлевают, получение IP отменяет таймер. С пустым набором
  профилей экран остаётся офлайн. Обычный Compact продолжает ждать IP.
  Специализированный замер `NAWSERVER_DEMO_MEMORY_BREAKDOWN` сохраняет
  прежнее 60-секундное ограничение запуска замера.

## Общая разметка LCD7

Два профиля для общей Waveshare ESP32-S3 LCD7 16 МиБ используют одинаковые
диапазоны. Таблицу `touch_lcd7` сверили с `compact/esp/partitions.s3.csv`.

| Раздел | Начало | Размер |
| --- | ---: | ---: |
| NVS | `0x9000` | `0x6000` |
| PHY | `0xF000` | `0x1000` |
| OTA 0 | `0x10000` | `0x500000` |
| Данные OTA | `0x510000` | `0x2000` |
| OTA 1 | `0x520000` | `0x500000` |
| SPIFFS `project` | `0xC00000` | `0x400000` |

Другие таблицы разделов остаются штатными для своих плат. Проверка компиляции
и образа не подтверждает подключение к Wi-Fi или совместимость с данными конкретной платы.
Во всех шести записях сгенерированного `partitions.bin` профиля
`s3_tcp_mcp` проверены имена, смещения и размеры из таблицы выше.

## Проверка сборок 16.11.2026

Команды выполняются из каталога соответствующего демо. Для окружений `*_idf6`
используется ESP-IDF 6.1. Остальные используют ESP-IDF 5.5.6. Стенд проверяет
компиляцию и линковку с публичной Git-зависимостью. Прошивка, COM и runtime
в этот прогон не входят.

Проверка синтаксиса штатным GCC прошла для `main.cpp` всех шести демо и
файла менеджера из закреплённого NaWFstore в каждом из этих окружений.
В таблице отдельно приведены результаты выпуска образов.
В таблице сохранены результаты на дату записи. FAIL означает завершившуюся
ошибку. Отсутствие результата означает, что замер тогда не был завершён.

Подготовка веб-ресурсов описана в README [C6](../examples/c6_lcd147/README.md),
[LCD7](../examples/touch_lcd7/README.md) и [Showcase](../examples/showcase/README.md).
Сборки C6 используют существующий упакованный заголовок веб-ресурсов.
Для проверки версии Xtensa выбран установленный `14.2.0+20260121`.
Сбой раннего запуска из переименованного каталога вынесен за пределы матрицы.

| Демо | Команда | Результат |
| --- | --- | --- |
| `minimal` | `pio run -j 3 -e c3` | FAIL · UTF-8 fixture до настройки self-test |
| `minimal` | `pio run -j 3 -e c3_std` | PASS · RAM 38332 Б · Flash 1005570 Б |
| `minimal` | `pio run -j 3 -e esp32` | PASS · RAM 43040 Б · Flash 949513 Б |
| `minimal` | `pio run -j 3 -e s2` | PASS · RAM 41352 Б · Flash 916482 Б |
| `minimal` | `pio run -j 3 -e s3` | Результата на 16.11.2026 нет |
| `minimal` | `pio run -j 3 -e c6` | Результата на 16.11.2026 нет |
| `minimal` | `pio run -j 3 -e c3_idf6` | Результата на 16.11.2026 нет |
| `minimal` | `pio run -j 3 -e c3_tcp` | Результата на 16.11.2026 нет |
| `minimal` | `pio run -j 3 -e c3_tcp_idf6` | Результата на 16.11.2026 нет |
| `minimal` | `pio run -j 3 -e c3_tcp_mcp` | Результата на 16.11.2026 нет |
| `minimal` | `pio run -j 3 -e c3_tcp_mcp_idf6` | Результата на 16.11.2026 нет |
| `showcase` | `pio run -j 3 -e c3` | PASS · RAM 56772 Б · Flash 1195012 Б |
| `showcase` | `pio run -j 3 -e c3_tcp` | PASS · RAM 56772 Б · Flash 1195012 Б |
| `showcase` | `pio run -j 3 -e c3_idf6` | FAIL · путь принудительного include в PlatformIO |
| `showcase` | `pio run -j 3 -e c3_tcp_idf6` | FAIL · путь принудительного include в PlatformIO |
| `showcase` | `pio run -j 3 -e c3_tcp_mcp` | Результата на 16.11.2026 нет |
| `showcase` | `pio run -j 3 -e c3_tcp_mcp_idf6` | Результата на 16.11.2026 нет |
| `touch_lcd7` | `pio run -j 3 -e s3` | FAIL |
| `touch_lcd7` | `pio run -j 3 -e s3_tcp` | FAIL · проверка версии toolchain |
| `touch_lcd7` | `pio run -j 3 -e s3_tcp_mcp` | PASS · RAM 65996 Б · Flash 1590745 Б |
| `touch_lcd7` | `pio run -j 3 -e s3_tcp_mcp_yyjson` | PASS · RAM 65996 Б · Flash 1701561 Б |
| `c6_lcd147` | `pio run -j 3 -e c6` | FAIL |
| `c6_lcd147` | `pio run -j 3 -e c6_tcp` | FAIL · отсутствовал сгенерированный assets.hpp |
| `c6_lcd147` | `pio run -j 3 -e c6_tcp_mcp` | PASS · RAM 67828 Б · Flash 1394138 Б |
| `c6_lcd147` | `pio run -j 3 -e c6_tcp_mcp_yyjson` | PASS · RAM 82164 Б · Flash 1510318 Б |
| `sse` | `pio run -j 3 -e c3` | PASS · RAM 33316 Б · Flash 925050 Б |
| `compact/esp` | `.\Build.ps1 -Target esp32 -StatusProtocol sse -BuildDirectory .build/recheck-esp32-sse` | FAIL |
| `compact/esp` | `.\Build.ps1 -Target esp32 -StatusProtocol ws` | FAIL · проверка версии toolchain |
| `compact/esp` | `.\Build.ps1 -Target esp32c3 -StatusProtocol sse` | PASS |
| `compact/esp` | `.\Build.ps1 -Target esp32c3 -StatusProtocol ws` | PASS |
| `compact/esp` | `.\Build.ps1 -Target esp32c6 -StatusProtocol sse` | PASS |
| `compact/esp` | `.\Build.ps1 -Target esp32c6 -StatusProtocol ws` | PASS |
| `compact/esp` | `.\Build.ps1 -Target esp32s3 -StatusProtocol sse` | PASS |
| `compact/esp` | `.\Build.ps1 -Target esp32s3 -StatusProtocol ws` | PASS |

Вне матрицы — синтетический `compile_check`, RP2350 и хостовые демо.
`compact/esp` также содержит отдельные профили замеров памяти и link-only.
Они используют те же исходники, но их измерения в эту сетевую матрицу не входят.

## Точечный повтор 08.12.2026

Проверены исходники `27c4e4dc2c3b5f6387ba6c0786700ef1a72d85ba` с двумя
исправлениями сборки. Корневой `CMakeLists.txt` связывает `nvs_flash` после
загрузки `sdkconfig`, если включены API-ключи. В `examples/minimal/main/CMakeLists.txt`
узкий флаг `-fno-char8_t` применяется к обоим тестовым файлам, которые передают
байты UTF-8 в интерфейс `const char *`. Минимальная конфигурация IDF 5.5.6
с выключенными ключами подтверждила отсутствие `nvs_flash` в графе и исходников
хранилища в compile database.

Семь конфигураций собраны нативным CMake/Ninja с установленными SDK из PlatformIO.
Для Compact настройку выполнил `Build.ps1`. Для SSE воспроизведён `partitions.csv`
из PlatformIO. C6, Showcase и LCD7 собраны с уже упакованными веб-ресурсами.
IDF 5.5.6 использовал GCC `14.2.0+20260121`, IDF 6.1 — GCC `15.2.0+20251204`.
ESP-IDF Component Manager разрешил закреплённую ревизию NaWFstore. Для
упаковки использован установленный `esptool` 5.1.0.

Все семь проверок завершились успешно. Сгенерированы загрузчик, ELF и образ
приложения, проверено размещение образа в разделе. DRAM измерена как сумма
`.dram0.data`, `.dram0.bss` и `.noinit` из ELF.

| Демо и профиль | Чип | ESP-IDF | Образ, Б | Статическая DRAM, Б |
| --- | --- | --- | ---: | ---: |
| `minimal` · `c3` | ESP32-C3 | 5.5.6 | 1 005 040 | 38 332 |
| `minimal` · `c3_idf6` | ESP32-C3 | 6.1 | 1 021 296 | 40 216 |
| `showcase` · `c3_idf6` | ESP32-C3 | 6.1 | 1 206 432 | 58 144 |
| `c6_lcd147` · `c6` | ESP32-C6 | 5.5.6 | 1 237 280 | 63 520 |
| `touch_lcd7` · `s3` | ESP32-S3 | 5.5.6 | 1 438 304 | 65 832 |
| `sse` · `c3` | ESP32-C3 | 5.5.6 | 925 728 | 33 332 |
| `compact/esp` · `esp32`, SSE | ESP32 | 5.5.6 | 927 712 | 36 320 |

Таблица LCD7 подтверждена в сгенерированном образе разделов. Проверка SSE
подтвердила исходные границы `partitions.csv` и выдала предупреждение о старом
имени `littlefs` у раздела с подтипом `0x82`. Весь прогон выполнен на компьютере.
Прошивка, COM, проверка Wi-Fi на платах и замеры heap в рантайме в него не входили.

Тест LCD7 на компьютере с подставным таймером проверил пять сценариев.
Пустой набор остаётся офлайн, первоначальное окно составляет 20 секунд,
повторный разрыв его не продлевает, получение IP отменяет отсчёт, последующий
разрыв начинает новое окно. Физическая проверка Wi-Fi и перезапуска не выполнялась.
