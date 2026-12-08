# Флаги примеров, стендов и инструментов

[English](readme_build_flags_profiles.md) · [Справочник флагов библиотеки](readme_build_flags_ru.md)

Эти настройки относятся к опубликованным проектам примеров, стендов и инструментов. `NAWSERVER_DEMO_*` не входят в контракт библиотеки. Если флаг читает только `Build.ps1`, передавайте его параметром PowerShell. Параметр кэша и C++ define действуют только там, где проект их читает. Настройки SDK и зависимости по-прежнему принадлежат выбранной платформе.

## Compact ESP / Pico / host

Источники: [Compact ESP](../examples/compact/esp/main/CMakeLists.txt), [обёртка ESP](../examples/compact/esp/Build.ps1), [Compact Pico](../examples/compact/rp/CMakeLists.txt), [Compact host](../examples/compact/host/CMakeLists.txt), [рабочие размеры](../examples/compact/common/demo.cpp).

| Настройка | Контекст и значение по умолчанию | Назначение и память |
| --- | --- | --- |
| `NAWSERVER_DEMO_STATUS_WS` | `OFF` / `0` | Выбирает WebSocket вместо SSE для статуса Compact. Host-проект Compact собирает оба варианта отдельными целями. |
| `NAWSERVER_DEMO_COMPACT_VERSION` | `0.1.0-compact` | Идентификатор ESP-прошивки в дескрипторе приложения. Обёртка сборки принимает его через `-Version`. Протоколы и размеры пулов не меняет. |
| `NAWSERVER_DEMO_TX_MEMORY_MODE` | `0` | `0` выделяет payload по мере работы, `1` заранее выделяет все heap-блоки, `2` резервирует статическую арену payload. Для режимов 1/2 резерв равен числу блоков × размер блока, по умолчанию 4 КиБ. Метаданные считаются отдельно. |
| `NAWSERVER_DEMO_TX_EXECUTOR` | `0` (ESP) | `0` — выделенная TX-задача, `1` — кооперативная обработка. Меняется расход на задачу, а предел payload очереди сохраняется. Измерительные профили README обычно выбирают кооперативный TX независимо от этого флага. |
| `NAWSERVER_DEMO_TX_METADATA_MODE`, `NAWSERVER_DEMO_TX_METADATA_STATIC_BYTES` | `0`, `2048` B | Режим `0` использует аллокатор, `1` резервирует статическую арену указанного размера (256–65536 Б), `2` размещает метаданные строго в PSRAM S3. Pico поддерживает режимы 0/1. Арена должна вместить таблицы соединений и заданий. |
| `NAWSERVER_DEMO_TX_INTERNAL_ONLY`, `NAWSERVER_DEMO_TX_PAYLOAD_PSRAM` | ESP: `1`, `0` | По умолчанию держат TCP/TX внутри SRAM в ESP-стенде. Второй флаг размещает TX payload строго в PSRAM S3 и несовместим со статической ареной payload. Считайте и общий расход, и остаток внутренней SRAM. |
| `NAWSERVER_DEMO_TX_BLOCKS`, `NAWSERVER_DEMO_TX_BLOCK_BYTES` | `4`, `1024` B | Диапазоны обёртки/Pico — 2–12 блоков и 768–4096 Б на блок с кратностью 16. Произведение задаёт потолок payload. Для SSE целый кадр должен помещаться в блок. |
| `NAWSERVER_DEMO_HTTP_JOBS`, `NAWSERVER_DEMO_CONNECTIONS` | `2`, `4` | Число одновременно обслуживаемых HTTP-заданий и принятых соединений. Обёртка/Pico: 2–8 заданий, соединений минимум задания + 2 потока и максимум 12. Дополнительные задания допускают выделение заголовков по 1 КиБ, тел ответов по 1 КиБ и отдельных заголовков ответов плюс таблицы и тела запросов. |
| `NAWSERVER_DEMO_INGRESS_SLOTS` | ESP `2` (1–12) | Число входных мест для чтения заголовков, независимо от числа HTTP-заданий. В Compact одно место использует 1024 Б под заголовки плюс метаданные парсера. |
| `NAWSERVER_DEMO_UPLOAD_TIMEOUT_MS` | `120000` ms; Pico cache `600000` ms | Общий срок обмена/загрузки прошивки Compact. Увеличивайте для медленной контролируемой передачи с отдельным пределом бездействия. Размер буфера не равен этому числу. |

Например, сборка Compact C3 для подбора памяти оставляет ленивое выделение TX и ограничивает очередь тремя блоками по 1024 Б. Обёртка использует установленный SDK проекта:

```powershell
./examples/compact/esp/Build.ps1 -Target esp32c3 -NAWSERVER_DEMO_MEMORY_PROFILE tight `
  -NAWSERVER_DEMO_TX_BLOCKS 3 -NAWSERVER_DEMO_TX_BLOCK_BYTES 1024
```

## Измерительные профили Compact ESP

| Настройка | Контекст и значение по умолчанию | Назначение и память |
| --- | --- | --- |
| `NAWSERVER_DEMO_MEMORY_PROFILE` | `baseline` (Build.ps1) | `lowmem` и `tight` уменьшают пулы Wi-Fi/lwIP, число сокетов, окна TCP и очередь сообщений. `readme` фиксирует настройки SDK для замеров README. Используйте отдельный каталог сборки для профиля. |
| `NAWSERVER_DEMO_README_PROFILE` | `0` | `0` запускает обычную Compact, `1`/`2`/`3` — отдельные стенды Мини/Нормальный/Максимальный (HTTP и 0/3/6 клиентов WS, 0/0/4 SSE). Фиксированные размеры в профиле имеют приоритет над параметрами обычной Compact. |
| `NAWSERVER_DEMO_PSRAM`, `NAWSERVER_DEMO_PSRAM_PROFILE` | `off`, `caps` (Build.ps1) | `on` относится к профилю Compact S3 с octal PSRAM. `caps` использует выделения с указанными capabilities, `wide` разрешает использование PSRAM общим `malloc`. Оба профиля отключают прямое выделение Wi-Fi/lwIP в PSRAM. Сравнивайте внутреннюю SRAM, PSRAM и настройки SDK отдельно. |
| `NAWSERVER_DEMO_MAIN_STACK` | `8192` B (Build.ps1) | `6144` проверяет уменьшенный стек main и экономит 2048 Б резерва main. Стек HTTP-задачи Compact остаётся 8192 Б. |
| `NAWSERVER_DEMO_CPU_STATS`, `NAWSERVER_DEMO_CPU_SAMPLE_INTERVAL_MS` | `1`, `1000` ms | Defines ESP-платформы. Отключение сэмплера исключает его мьютекс, счётчики и код. Растущей heap-очереди нет. Интервал должен быть положительным. |
| `NAWSERVER_DEMO_STACK_DIAGNOSTICS`, `NAWSERVER_DEMO_MEMORY_SAMPLER` | `OFF` | Минимум свободного стека задач и выборки internal/PSRAM через USB соответственно. Диагностика влияет на замеры времени; не используйте такой образ как чистую базу. |
| `NAWSERVER_DEMO_MEMORY_PROBE`, `NAWSERVER_DEMO_MEMORY_BREAKDOWN`, `NAWSERVER_DEMO_MEMORY_TRACE` | `OFF` | Из двух стендов запуска probe/breakdown выбирайте один. Трассировка требует breakdown и отдельной сборки. Добавляет 256 × `sizeof(heap_trace_record_t)` статической памяти плюс инструментацию SDK. Эти стенды могут линковать IDF HTTPD только как эталон сравнения. |
| `NAWSERVER_DEMO_MEMORY_LINK_PROFILE` | `0` | Линкерное сравнение: `0` обычная сборка, `1` сеть, `2` эталон SDK HTTPD, `3` простой NaWServer HTTP, `4` managed HTTP/TX. Образы ненулевых профилей служат только для измерений и не являются отдельными backend библиотеки. |
| `NAWSERVER_DEMO_ASYNC_PROBE` | `OFF` | Требует профиль README 3. Добавляет периодическую прикладную нагрузку и диагностические маршруты. В измеренном образе добавляет стек 3072 Б на ядро, инструментацию и около 64 КиБ неизменяемых данных во Flash. [Замеры нагрузки](readme_async_workload_ru.md). |
| `NAWSERVER_DEMO_FULL_STOP_PROBE`, `NAWSERVER_DEMO_NATIVE_ACCEPT_DIAGNOSTICS`, `NAWSERVER_DEMO_TX_BULK_PROBE` | `OFF` | Stop/restart требует memory probe или sampler; счётчики native accept требуют sampler; генератор TX определён для S3/SSE и увеличивает срез I/O и буфер копируемого ответа до 4096 Б. |

**Масштаб расходов.** На C3/S3 с ESP-IDF 5.5.6 без PSRAM измерительный профиль 1 потребовал примерно 19 КиБ heap при запуске HTTP, профили 2/3 — примерно 32–41 КиБ. Это сочетания маршрутов и ёмкостей, а не цена одного флага. В отдельном сравнении выделенный TX-поток стоил на 4484 Б динамической SRAM больше кооперативного в простое; статические секции совпали. В диагностических отдельных компоновках переход «сеть → наш простой HTTP» дал около +89/+77 КиБ отображаемых Flash-секций и +1,7/+1,5 КиБ статической SRAM на C3/S3. Эти сравнения не задают универсальный бюджет. [Профили](readme_profile_benchmarks_ru.md) · [Heap и линкер](../examples/compact/MEMORY_BRICKS_RU.md)

## Полные демонстрации

Источник значений: [общий профиль ключей](../examples/common/demo_key_config.hpp), [Showcase](../examples/showcase/main/CMakeLists.txt), [полный Pico](../examples/rp2350_pico2_w/CMakeLists.txt).

| Настройка | Контекст и значение по умолчанию | Назначение и память |
| --- | --- | --- |
| `NAWSERVER_DEMO_API_KEYS` | `NAWSERVER_API_KEYS && NAWSERVER_AUTH && NAWSERVER_CLIENT_QUOTAS` | Подключает в полном демо обслуживание ключей и связанных квот. Это настройка примера, а не другое имя модуля библиотеки. |
| `NAWSERVER_DEMO_SHARED_CLIENTS`, `NAWSERVER_DEMO_SHARED_HTTP`, `NAWSERVER_DEMO_BOOTSTRAP_HTTP` | `2`, `3`, `3` до настроек конкретного примера | Общие профили страниц, HTTP-квота профиля и квота bootstrap. Showcase C3 и полный Pico задают одну общую страницу, прочие Showcase — две. Это политика; физический резерв задаётся отдельно. |
| `NAWSERVER_DEMO_HTTP_RESERVED_REQUESTS`, `NAWSERVER_DEMO_HTTP_INITIAL_REQUESTS`, `NAWSERVER_DEMO_HTTP_MAXIMUM_REQUESTS` | `reserved`, `initial`, `max` | С политикой ключей демо: `reserved = API_KEYS_MAX + bootstrap`, `initial = reserved`. Без неё `reserved=0`, `initial=2`. Обычно `max = initial + shared_clients + 1`; полный Pico фиксирует 10. Стартовые рабочие места растут с `initial`, динамика ограничена `max` и бюджетом буферов. |
| `NAWSERVER_DEMO_HTTP_BODY_BYTES`, `NAWSERVER_DEMO_LED_GPIO` | `1024` B, `-1` | Ограничивают тело запроса полного демо и выбирают вывод светодиода. При `-1` светодиод выключен. Предел тела ограничивает допустимые данные, не создаёт отдельный постоянный пул. |

`NAWSERVER_DEMO_WIFI_SSID` и `NAWSERVER_DEMO_WIFI_PASSWORD` задаются локально примером, который принимает заголовок Wi-Fi. В отдельных вариантах LCD применяются `NAWSERVER_DEMO_LCD7_WIFI_SSID` и `NAWSERVER_DEMO_LCD7_WIFI_PASSWORD`. При использовании профилей NaWFstore следуйте инструкции примера. `NAWSERVER_DEMO_WIFI_PREFER_WPA3` в Compact Pico выбирает WPA3 вместо WPA2 (пример задаёт `0`). `NAWSERVER_DEMO_OBS_ADDRESS` и `NAWSERVER_DEMO_OBS_PORT` принадлежат OBS-стенду, не `WSClient`; используйте отдельные локальные настройки. По умолчанию адрес пуст, порт — `4455`. Эти значения не резервируют пул NaWServer. [Настройка Compact ESP](../examples/compact/esp/README.md) · [OBS](../examples/ws_client/esp_obs/README.md)

## Настройки Pico

| Настройка | Контекст и значение по умолчанию | Назначение и память |
| --- | --- | --- |
| `NAWSERVER_DEMO_RP_RTOS_HEAP_BYTES`, `NAWSERVER_DEMO_RP_LWIP_HEAP_BYTES` | `163840`, `32768` B | Раздельные heap FreeRTOS и lwIP в Compact Pico. Ёмкости резервируют близкий объём RAM и не равны доступной C++ heap. |
| `NAWSERVER_DEMO_RP_PBUF_POOL_SIZE`, `NAWSERVER_DEMO_RP_TCP_SEGMENTS`, `NAWSERVER_DEMO_RP_TCP_PCB_COUNT`, `NAWSERVER_DEMO_RP_NETCONN_COUNT` | `24`, `48`, `12`, `16` | Число элементов SDK-пулов пакетов, сегментов, PCB и netconn. Рост добавляет RAM SDK (число × выровненный размер элемента). Netconn также ограничивает соединения приложения и задаёт ёмкость ожидания lwIP в библиотеке. |
| `NAWSERVER_DEMO_RP_TASK_DIAGNOSTICS`, `NAWSERVER_DEMO_RP_STARTUP_MEASURE`, `NAWSERVER_DEMO_RP_NO_WEB_BASELINE`, `NAWSERVER_DEMO_RP_PROBE_CYCLES` | `OFF`, `OFF`, `OFF`, `1` | Диагностика Compact Pico: минимум стека, снимки запуска, компоновочная база без веба и число циклов stop/restart (1–5). Учёт задач добавляет статическую память. Сборка без веба нужна для сравнения. |
| `NAWSERVER_DEMO_RP_LVGL_PATH` | Пусто | Путь к исходникам LVGL включает Compact HDMI для Pico 2 W с Pico DVI Sock. Профиль использует системную частоту 125 МГц и heap LVGL 24 КиБ. При пустом пути код HDMI, LVGL и видеобуферы исключены из сборки. [Лицензия развёртки](../examples/compact/rp/LICENSE.pico-examples.txt) |
| `NAWSERVER_DEMO_HDMI_SCALE` | `2` | Только Compact HDMI. `2` рисует 320×80 и удваивает пиксели в области 640×160. `1` рисует 640×160. Буферы строк, DMA и рисования занимают около 67 или 124 КиБ соответственно, плюс 24 КиБ heap LVGL. Полная развёртка HDMI остаётся 640×480. |
| `NAWSERVER_DEMO_RP_HDMI_LVGL_PATH`, `NAWSERVER_DEMO_RP_NACBORUI_PATH`, `NAWSERVER_DEMO_RP_TINYCBOR_PATH` | Путь LVGL пуст | Первый путь включает сборку полного приложения Pico HDMI для раздела NaBootloader. Остальные задают зависимости сцен. Обе сборки HDMI задают локальный флаг демо `NAWSERVER_DEMO_RP_HDMI=1`. Расход Flash и RAM зависит от сцены и видеорежима. [Настройка полного HDMI и замеры](../examples/rp2350_pico2_w/HDMI.ru.md) |
| `NAWSERVER_DEMO_LITTLEFS_PATH`, `NAWSERVER_DEMO_WIFI_CONFIG_DIR` | Каталоги зависимости и заголовка примера | Выбирают исходники LittleFS и каталог локального заголовка Wi-Fi для Compact Pico. Это пути CMake, не флаги препроцессора библиотеки. |
| `NAWSERVER_DEMO_RP_BOUNDED_WIFI_WAIT`, `NAWSERVER_DEMO_FILE_READERS` | `OFF`, `2` | Только полный Pico. Первый флаг включает эксперимент ожидания CYW43; штатный FreeRTOS-профиль использует стандартный драйвер. Второй ограничивает файловые чтения; на слот приходится статический `AssetReader`, отдельный от открытого файлового дескриптора. |

Роли `NAWSERVER_PICO_HTTP_STACK_WORDS`, `NAWSERVER_PICO_TX_STACK_WORDS`, `NAWSERVER_PICO_STREAM_STACK_WORDS` и `NAWSERVER_LWIP_SOCKET_COUNT` описаны в [справочнике библиотеки](readme_build_flags_ru.md). Compact Pico передаёт их в библиотеку из своего проекта CMake.

## Тесты и инструменты

| Настройка | Контекст и значение по умолчанию | Назначение и память |
| --- | --- | --- |
| `NAWSERVER_HOST_TCP_MANAGED` | `host/`, `ON` | Включает managed engine в host-стенде и подключающих его тестах. Самостоятельная библиотека использует `NAWSERVER_TCP_MANAGED` или аргумент `MANAGED`. |
| `NAWSERVER_MCP`, `NAWSERVER_JSON_BOUNDED`, `NAWSERVER_JSON_YYJSON`, `NAWSERVER_JSON_RAPIDJSON` | `host/`, все `OFF` | Включите MCP и ровно один reader. Численные параметры и переиспользование target описаны в справочнике библиотеки. Корневой standalone CMake не читает эти значения кэша. |
| `NAWSERVER_JSON_BACKEND` | `tools/mcp`, `tools/json_bench`, `bounded` | Инструменты принимают `bounded`, `yyjson` или `rapidjson`. Эта настройка кэша существует отдельно от выбора IDF. Подключение reader не включает production MCP endpoint. |
| `NAWSERVER_BENCH_EXISTING_YYJSON`, `NAWSERVER_BENCH_EXISTING_RAPIDJSON` | Замеры JSON, `OFF` | Включите не более одного флага, чтобы смоделировать приложение с уже используемым reader. Flash относится к переиспользованию зависимостей, не к цене добавления reader с нуля. |
| `NAWSERVER_BUILD_WIRE_FUZZERS` | `tests/`, `OFF` | Собирает отдельные HTTP/WS fuzz-бинарники с Clang libFuzzer/ASan/UBSan. Инструментация и бинарники не входят в прошивку. |
| `NAWSERVER_WS_CLIENT_TESTS` | `examples/ws_client/`, `OFF` | Собирает тесты WS-клиента и общего wire. Сам по себе не включает WSS. `tests/tls_client` и `tests/tls_server` — отдельные цели со своими `NAWSERVER_TLS_CLIENT` и `NAWSERVER_TLS_SERVER`, по умолчанию `OFF`. |
| `NAWSERVER_DEMO_PROFILE_TEST_OUTPUT` | Скрипт профиля Minimal | Обязательный каталог вывода CMake-скрипта тестовых метаданных платы. Это не функция прошивки; указывайте игнорируемый каталог сборки. |

Пример настройки замера JSON в отдельном каталоге сборки:

```text
cmake -S tools/json_bench -B local/json-bench -DNAWSERVER_JSON_BACKEND=rapidjson
```

Переменные окружения стендов `NAWSERVER_DEMO_MONITOR_URL`, `NAWSERVER_C6_URL`, `NAWSERVER_SOURCE_ADDRESS`, `NAWSERVER_BROWSER_EXECUTABLE` и `NAWSERVER_TEST_ASSET_ROOT` не меняют компилируемую библиотеку. Сборочные инструменты отдельно находят Node или Go. `NAWSERVER_TEST_TCP`, `NAWSERVER_JSON_BENCH_HOST`, `NAWSERVER_HTTP_TEST_ASSETS` и вычисляемые CMake-имена (например, `NAWSERVER_DEMO_HTTP_TEST_BOARD`, `NAWSERVER_DEMO_STREAM_EXCLUDE`, `NAWSERVER_DEMO_TX_ALIGNMENT_REMAINDER`) — детали реализации теста/сборки, а не пользовательские переключатели. Исторические эксперименты и результаты не добавляют поддерживаемых флагов.
