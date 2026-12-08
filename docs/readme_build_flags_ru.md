# NaWServer: флаги сборки и константы

[English](readme_build_flags.md) · [Flash и RAM по функциям](readme_build_flags_memory_ru.md) · [Флаги демо и инструментов](readme_build_flags_profiles_ru.md)

Это справочник по конфигурации библиотеки. Ниже указаны значения из исходников. Демо и пользовательские профили могут задавать свои. В таблице памяти отдельно указаны платформа, база сравнения и состав измерений.

## Выберите способ сборки

| Точка входа | Куда передавать настройки |
| --- | --- |
| Корневая сборка CMake | Передайте **опции CMake** `NAWSERVER_*` из таблицы функций через `cmake -D`. Линкуйте `NaWServer::NaWServer`. |
| Встраивание в CMake | Подключите `cmake/NaWServer.cmake` и вызовите `nawserver_add_library(target …)`. Для одного клиента используйте `cmake/NaWServerWSClient.cmake` и `nawserver_add_wsclient(target …)`. Аргументы из таблицы передавайте самой фабрике. Значения корневого кэша не настраивают независимый вызов фабрики. |
| Компонент ESP-IDF | Выберите NaWServer в menuconfig или внесите `CONFIG_NAWSERVER_*` в `sdkconfig.defaults` приложения. Существующий `sdkconfig` может переопределить этот файл. |
| Стенд и утилиты репозитория | Собирайте `host/` или каталог конкретного инструмента. Это отдельные CMake-проекты со своими опциями. См. [флаги демо и инструментов](readme_build_flags_profiles_ru.md). |

Используйте определения, экспортируемые целью сборки. **C++ define** через `target_compile_definitions` влияет на компилируемый код. Он сам не меняет набор исходников и зависимостей SDK. Значения констант, меняющих публичный тип, должны совпадать у библиотеки и всех потребителей. При изменении ABI пересоберите их.

Опция корневого CMake `NAWSERVER_PLATFORM` по умолчанию пуста. Windows и Linux определяются автоматически; для настроенной сборки Pico SDK укажите `pico`. Фабрики принимают `PLATFORM windows|linux|pico` с тем же автоопределением. ESP-IDF сам выбирает свой адаптер. См. [переносимую сборку](readme_portable_build_ru.md).

## Включение функций

В колонке IDF приведены значения при выполненных зависимостях Kconfig. `y/n` соответствуют ON/OFF. Прямой вызов полной фабрики всегда создаёт HTTP-сервер.

| Опция корневого CMake | По умолчанию | ESP-IDF и значение | Аргумент фабрики CMake | Назначение и когда включать |
| --- | --- | --- | --- | --- |
| `NAWSERVER_SERVER` | ON | `CONFIG_NAWSERVER_SERVER=y` | `nawserver_add_library` | Входящий HTTP/1.1 и серверный рантайм. OFF для приложения, которое только подключается само. Если выключены и сервер, и WSClient, корневой CMake экспортирует интерфейсную цель. |
| `NAWSERVER_WEBSOCKET` | ON | `CONFIG_NAWSERVER_WEBSOCKET=y`, нужен сервер | `NO_WEBSOCKET` исключает | Входящие WebSocket. Включайте для постоянного двустороннего обмена. Независим от исходящего клиента. |
| `NAWSERVER_SSE` | ON | `CONFIG_NAWSERVER_SSE=y`, нужен сервер | `NO_SSE` исключает | События от сервера к клиенту поверх HTTP. Подходит для статуса, прогресса, панелей. Приложение создаёт и запускает SSE-адаптер, когда он нужен. |
| `NAWSERVER_TCP_MANAGED` | ON | `CONFIG_NAWSERVER_TCP_MANAGED=n`, нужен сервер | `MANAGED` включает; у прямой фабрики OFF | Управляемые HTTP-буферы, обработка I/O порциями и ограниченный keep-alive. В рантайме задайте `TcpOptions.http_memory`, `managed` и `keep_alive`. Сам флаг не запускает пул и не включает keep-alive. |
| `NAWSERVER_AUTH` | ON | `CONFIG_NAWSERVER_AUTH=y`, нужен сервер | `NO_AUTH` исключает | Провайдеры аутентификации. Включайте для защищённых маршрутов и прикладных principals. Флаг не делает защищённые маршруты общедоступными. |
| `NAWSERVER_CLIENT_QUOTAS` | ON | `CONFIG_NAWSERVER_CLIENT_QUOTAS=y`, нужен сервер | `NO_CLIENT_QUOTAS` исключает | Ранняя политика квот различает клиентов и позволяет выделить резерв допуска. Приложение подключает middleware и задаёт его таблицы. Независима от аутентификации и управляемых буферов. |
| `NAWSERVER_API_KEYS` | ON с полной целью | `CONFIG_NAWSERVER_API_KEYS=y`, независим от сервера | `NO_API_KEYS` исключает | Хранилище постоянных ключей с платформенным адаптером там, где он предусмотрен. Отключайте, если приложение такие ключи не создаёт и не проверяет. На аутентификацию и квоты отдельно не влияет. Корневая сборка только клиента исключает хранилище; для аналогичного IDF-профиля укажите n явно. |
| `NAWSERVER_WS_CLIENT` | OFF | `CONFIG_NAWSERVER_WS_CLIENT=n` | `WS_CLIENT` у полной цели или отдельная `nawserver_add_wsclient` | Исходящий WebSocket. Включайте, когда приложение само открывает соединение. Приложение владеет буферами RX/upgrade/TX, планированием и переподключением. |
| `NAWSERVER_TLS_SERVER` | OFF | `CONFIG_NAWSERVER_TLS_SERVER=n`, нужен сервер | `TLS_SERVER` | Входящие HTTPS, WSS и SSE по HTTPS. Передайте пару PEM/DER, выберите защищённый транспорт и задайте лимиты сессий/рукопожатий. Используйте прямую передачу TX. |
| `NAWSERVER_TLS_CLIENT` | OFF | `CONFIG_NAWSERVER_TLS_CLIENT=n`, нужен WSClient | `TLS_CLIENT`; полная фабрика также требует `WS_CLIENT` | Исходящий WSS с обязательными доверенным CA и именем сервера. Клиентский сертификат опционален. Укажите TLS в endpoint; при ошибке соединение отклоняется. Роли TLS независимы. |
| `NAWSERVER_MCP` | Нет корневой опции | `CONFIG_NAWSERVER_MCP=n`, нужен сервер | Опция стенда `host/`, не аргумент фабрики | Локальный JSON-RPC endpoint инструментов. Включайте с одним JSON-reader, реестром инструментов и прикладными буферами. Корневая сборка не подключает MCP/JSON. |

Примеры из корня библиотеки:

```sh
cmake -S . -B local/build-http -DNAWSERVER_WEBSOCKET=OFF -DNAWSERVER_SSE=OFF -DNAWSERVER_API_KEYS=OFF
cmake -S . -B local/build-wss-client -DNAWSERVER_SERVER=OFF -DNAWSERVER_WS_CLIENT=ON -DNAWSERVER_TLS_CLIENT=ON
cmake -S host -B local/build-mcp -DNAWSERVER_MCP=ON -DNAWSERVER_JSON_BOUNDED=ON
```

Для IDF-профиля только исходящего WSS включите WSClient и клиентский TLS, выключите HTTP-сервер и API-ключи. В цепочку зависимостей ESP-IDF добавьте SDK-компонент `mbedtls` с выбранной ролью. Windows/Linux используют CMake-пакет Mbed TLS, Pico — цель `pico_mbedtls` из SDK. См. [серверный TLS](readme_tls_server_ru.md) и [WSClient](readme_ws_client_ru.md).

`NAWSERVER_API_KEYS=0` — результирующий C++ gate. В собственной интеграции одновременно исключайте исходники и зависимость платформенного хранилища. В штатной сборке используйте соответствующие опцию, Kconfig или аргумент фабрики из таблицы.

## Управляемые буферы и задачи

Размеры указаны в байтах, кроме строк с явными единицами. Настройки задают потолки и значения по умолчанию для реальных выделений. Одна компиляция модуля их не резервирует.

| ESP-IDF / C++ define | Значение по умолчанию и диапазон IDF | Когда менять |
| --- | --- | --- |
| `CONFIG_NAWSERVER_TCP_MANAGED_HEAD_BYTES` / `NAWSERVER_TCP_MANAGED_HEAD_BYTES` | 1024; 128–8192 | Если слоту managed HTTP нужны более длинные заголовки. Задаёт `TcpManagedOptions.header_bytes`. |
| `CONFIG_NAWSERVER_TCP_MANAGED_RESPONSE_BYTES` / `NAWSERVER_TCP_MANAGED_RESPONSE_BYTES` | 4096; 256–65536 | Если слоту нужен больший **копируемый** ответ. Крупные ресурсы обычно удобнее отправлять из неизменяемой памяти или потоком. Задаёт `response_body_bytes`. |
| `CONFIG_NAWSERVER_TCP_MANAGED_STREAM_BYTES` / `NAWSERVER_TCP_MANAGED_STREAM_BYTES` | 16384; 4096–65536 | Если приёму, callback и отправке WS нужна большая арена на клиента. В меню IDF доступно при managed + серверном WS. Задаёт `stream_bytes_per_client`. |
| `NAWSERVER_TCP_MANAGED_BODY_BLOCK_BYTES` | 1024, C++ | Размер временного блока managed-приёма тела. В отдельном backend задаётся через `request_body_block_bytes`. |
| `NAWSERVER_HTTP_BODY_BLOCK_BYTES` | 1024, C++ | Блок потокового приёма по умолчанию для маршрута, меняется в `HttpBodyStreamOptions`. Отдельно от размера буферизуемого HTTP body. |
| `NAWSERVER_TCP_TRANSMISSION_BLOCK_BYTES` | 5840, C++ (4 × 1460) | Размер блока общей TX по умолчанию для `TransmissionOptions.block_bytes`. Запуск очереди, лимиты payload/метаданных, число начальных блоков и порции выдачи задаются в рантайме. |
| `CONFIG_NAWSERVER_TCP_BUFFER_BYTES` / `CONFIG_NAWSERVER_SSE_BUFFER_BYTES` | 65536 / 16384; 1024–1048576 каждый | Независимые потолки запрошенных байтов TCP/SSE. Вне ESP-IDF меняйте параметры экземпляра в рантайме. Стеки, SDK networking и накладные расходы allocator учитываются отдельно. |
| `CONFIG_NAWSERVER_TCP_MEMORY_POLICY` / `CONFIG_NAWSERVER_SSE_MEMORY_POLICY` | 0; 0–4 | Размещение буферов TCP/SSE: 0 системный allocator, 1 только внутренняя RAM, 2 только PSRAM, 3 предпочтительно внутренняя, 4 предпочтительно PSRAM. Для 3/4 явно разрешён второй тип RAM. Стеки, TLS и память SDK отдельно. |
| `CONFIG_NAWSERVER_TCP_HTTP_STACK_SIZE` | 6144, с MCP 8192; 4096–65536 | Настройте стек ESP-IDF HTTP-задачи после проверки остатка на собственных callback, TLS и парсерах. При запуске каждой другой роли стек 4096 Б. |
| `NAWSERVER_PICO_HTTP_STACK_WORDS` / `NAWSERVER_PICO_TX_STACK_WORDS` / `NAWSERVER_PICO_STREAM_STACK_WORDS` | 3072 / 1024 / 1536 **слов**, C++ | Стек HTTP, отдельной TX-задачи и стримов на Pico. При 32-битном слове это 12 / 4 / 6 КиБ плюс служебная память RTOS. |
| `NAWSERVER_LWIP_SOCKET_COUNT` | `MEMP_NUM_NETCONN`, C++ адаптер lwIP | Согласуйте вместимость poll адаптера с SDK. Стек растёт на `sizeof(pollfd)` на запись. Сам флаг не меняет пулы SDK. |
| `NAWSERVER_FREERTOS_MUTEX` / `NAWSERVER_MUTEX_STORAGE_BYTES` | Полная фабрика Pico задаёт 1; хранилище 128 Б на mutex | Для собственного порта FreeRTOS. Размер должен вмещать `StaticSemaphore_t`; ABI единый для всей сборки. На остальных целях используется выбранная штатная синхронизация. |

Для одного экземпляра сначала настройте параметры рантайма. См. [буферы и размещение](readme_buffer_memory_ru.md), [общую передачу](readme_unified_transmission_ru.md) и [стоимость памяти](readme_build_flags_memory_ru.md).

## Идентичность, ключи и ранние заголовки

Это C++ define. Штатных опций кэша CMake и Kconfig у этих констант нет.

| Define | По умолчанию | Назначение и настройка |
| --- | --- | --- |
| `NAWSERVER_API_KEYS_MAX` | 4; 1–16 | Число слотов в хранилище. Размер сериализованной записи `24 + 62 × слоты` Б, две генерации плюс накладные расходы хранилища. В RAM есть рабочие слоты и временные записи чтения/записи. Смена числа слотов меняет формат; запланируйте явный перенос данных или выпуск ключей заново. |
| `NAWSERVER_ADMISSION_KEY_BYTES` | 64 | Максимум байтов идентичности на запись клиента. Увеличивайте только под более длинные идентификаторы: каждая запись занимает больше. |
| `NAWSERVER_ADMISSION_MAX_ACTIVE` | 32 | Число активных разрешений на экземпляр политики, фиксированная таблица. Отдельно от backlog и лимита сокетов. |
| `NAWSERVER_ADMISSION_MAX_RESERVED_KEYS` | 5 | Дополнительные записи резервных идентичностей сверх общей ёмкости шаблона. Сокеты и payload-буферы этим не резервируются. |
| `NAWSERVER_PAGE_ID_BYTES` | 32 | Длина page-ID. Влияет на временные массивы заголовка и составной идентичности в стеке. Выбирайте достаточное число байтов для несекретного ID приложения. |
| `NAWSERVER_AUTHORIZATION_MAX_BYTES` | 512 | Стековый буфер лимит + 1 Б в обработчиках, копирующих `Authorization`. Настройте под используемую схему. |
| `NAWSERVER_HEADER_REPLY_MAX_BYTES` | 512 | Лимит раннего ответа на стадии заголовков. Сам по себе память не выделяет; слишком длинный ответ отклоняется. |

Для минимальной прошивки ESP-IDF с `CONFIG_NAWSERVER_API_KEYS=y` добавьте
`nvs_flash` в зависимости компонента приложения. Жизненный цикл и параметры
рантайма описаны в [ключах API](readme_api_keys_ru.md) и [допуске клиентов](readme_admission_ru.md).

## JSON и MCP

Выберите строго один `NAWSERVER_JSON_BOUNDED`, `NAWSERVER_JSON_YYJSON` или `NAWSERVER_JSON_RAPIDJSON`. В IDF они образуют выбор `NAWSERVER_JSON_BACKEND` под MCP с bounded по умолчанию. В профиле IDF укажите один `CONFIG_NAWSERVER_JSON_*=y`. В стенде `host/` все три по умолчанию OFF; одновременно с MCP явно включите один reader. Для своей CMake-цели `nawserver_attach_json(target bounded|yyjson|rapidjson)` подключает один reader и общий writer. Выбор reader сам по себе MCP не включает.

Для компактного JSON начните с bounded. yyjson и RapidJSON имеют смысл для повторного использования зависимости приложения или когда по замерам выгоднее их профиль. `NAWSERVER_YYJSON_TARGET` и `NAWSERVER_RAPIDJSON_TARGET` принимают имена уже существующих совместимых CMake-целей. Строковая опция `NAWSERVER_JSON_BACKEND` в утилитах относится к этим утилитам, а не корневому CMake.

В IDF названия ниже получают префикс `CONFIG_`. Диапазоны IDF относятся к menuconfig. Стенд `host/` принимает числовые опции кэша при включённом MCP и иначе использует значения заголовков при сборке reader.

| Define | По умолчанию; диапазон IDF | Действие |
| --- | --- | --- |
| `NAWSERVER_JSON_INPUT_BYTES` | 4096; 128–65535 | Потолок байтов документа, не отдельный буфер. HTTP должен пропустить тело такого размера. |
| `NAWSERVER_JSON_STRING_BYTES` | 512; 16–65535 | Байты UTF-8 после декодирования строки или ключа. |
| `NAWSERVER_JSON_CONTAINER_ITEMS` | 32; 1–32767 | Число элементов или членов в одном контейнере независимо от глубины. |
| `NAWSERVER_JSON_DEPTH` | 8; 1–32 | Глубина контейнера, корень — уровень 1. Большая глубина может увеличить расход стека парсера и сериализатора. |
| `NAWSERVER_JSON_VALUE_CAPACITY` | 256; 8–65535 | Логические значения, включая имена ключей. Для bounded нужно 8 Б рабочей памяти на значение. |
| `NAWSERVER_JSON_WORKSPACE_BYTES` | 2048 bounded / 16384 yyjson / 8192 RapidJSON; 64–1048576 | Арена приложения на endpoint, переиспользуется и сама не растёт. В C++ default bounded — `8 × NAWSERVER_JSON_VALUE_CAPACITY`; в IDF default фиксирован на 2048, при повышении числа значений увеличьте арену отдельно. |
| `NAWSERVER_MCP_OUTPUT_BYTES` | 2048; 256–65535 | Буфер приложения для полного ответа. Увеличьте, если схемы или результат не помещаются. |

Вне Kconfig заголовки допускают 1–65535 для байтов входа/строк и числа элементов/значений, 1–32 для глубины и положительный workspace; вывод MCP по-прежнему 256–65535. Увеличение входного лимита отдельно не увеличивает арену, буфер ответа и стек. См. [JSON readers](readme_json_backends_ru.md) и [замеры](readme_build_flags_memory_ru.md).

## URL-декодер

`NAWSERVER_URL_DECODE_BACKEND` выбирает `NAWSERVER_URL_DECODE_LOOKUP` (1, по умолчанию) или `NAWSERVER_URL_DECODE_FROM_CHARS` (2). Передайте C++ define при сборке декодера с тем же значением во всех потребителях; одноимённой опции корневого кэша нет. Контракт обработки байтов одинаков. В Lookup есть таблица на 256 Б; сам decoder не использует heap. Меняйте вариант на основе замера на своём toolchain. См. [руководство URL-декодера](readme_url_decode_integration_ru.md).

## Производные имена и устаревшие настройки

`NAWSERVER_TCP_WEBSOCKET` и `NAWSERVER_TCP_SSE` выставляются сборкой или backend. Настраивайте модуль из таблицы, а не производный define. `NAWSERVER_SERVER`, `NAWSERVER_WS_CLIENT` и compile-определения TLS/auth/ключей экспортируются CMake-целями с учётом набора исходников. Внутренние `NAWSERVER_SOURCES_*`, сгенерированные CMake-пути `NaWServer_*_DIR`, ключи SDK `CONFIG_* / LWIP_* / PICO_*` и компиляторные опции относятся к своим слоям.

Старые смешанные имена, `NAWSERVER_MCP_CJSON`, `NAWSERVER_WIFI_SSID` и `NAWSERVER_WIFI_PASSWORD`, `NAWSERVER_TCP_ADMISSION*`, `NAWSERVER_HOST_TCP_ADMISSION*` и `CONFIG_NAWSERVER_BACKEND_HTTPD` / `CONFIG_NAWSERVER_BACKEND_TCP` не являются поддерживаемыми настройками. Укажите актуальные имена в чистом кэше. В текущем ESP-IDF-профиле SDK предоставляет сокеты для общего HTTP-движка. Источники значений: [корневой CMake](../CMakeLists.txt), [Kconfig](../Kconfig), [фабрики CMake](../cmake/NaWServer.cmake), [публичные заголовки](../include/NaWServer).
