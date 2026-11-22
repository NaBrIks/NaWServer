# WSClient — исходящий WebSocket

NaWServer::WSClient подключает приложение к WebSocket-серверу по RFC 6455.
Существующий WebSocketClient обозначает принятого сервером собеседника.
Исходящий клиент имеет собственный жизненный цикл и ограничения.

## Выбор модуля

| Настройка | По умолчанию | Назначение |
| --- | --- | --- |
| NAWSERVER_WS_CLIENT | OFF | Исходящий клиент в standalone CMake |
| CONFIG_NAWSERVER_WS_CLIENT | n | Исходящий клиент ESP-IDF |
| NAWSERVER_SERVER | ON | HTTP-сервер в standalone CMake |
| CONFIG_NAWSERVER_SERVER | y | HTTP-сервер ESP-IDF |
| NAWSERVER_WEBSOCKET / CONFIG_NAWSERVER_WEBSOCKET | ON / y | Серверный WebSocket |

Клиент использует общий WS_WIRE и существующий нативный TCP transport.
Standalone client-only цель исключает HTTP, серверные endpoints, connection
registry, worker и JSON. CONFIG_NAWSERVER_SERVER=n исключает HTTP-источники
также в ESP-IDF. API keys остаются независимым модулем, минимальный профиль
выключает CONFIG_NAWSERVER_API_KEYS.

Для отдельной цели подключить cmake/NaWServerWSClient.cmake и вызвать
nawserver_add_wsclient(my_ws_client PLATFORM windows), затем связать приложение
с my_ws_client. Функция nawserver_add_library принимает аргумент WS_CLIENT.
Корневая сборка принимает NAWSERVER_WS_CLIENT=ON, при NAWSERVER_SERVER=OFF
выбирается только клиент. CMake target передаёт одинаковые feature definitions
библиотеке и приложению.

## Память и вызовы

Приложение предоставляет три непересекающихся диапазона — message, handshake,
transmit. Размеры задаются статической инициализацией либо собственным
менеджером памяти. На ESP32 допускается размещение payload-буферов в PSRAM.
WSClientOptions::message_limit задаёт максимальную длину сообщения и должен
помещаться в message_capacity.

При connect выделяется один небольшой управляющий объект Impl.
Все payload-буферы принадлежат приложению. FrameDecoder принимает данные
непосредственно в конечный буфер сообщения. Исходящий payload заимствуется
на время send, маскирование копирует порции только в TX scratch.
Слишком большой send отклоняется до отправки кадра. Входящее превышение
лимита приводит к Close 1009.

Конструктор инертен. Приложение запускает transport и сеть, затем вызывает
connect, sendText/sendBinary, receive и close из одного владельца. Клиент
не создаёт worker, callbacks, динамические очереди или reconnect loop.
Буферы и transport должны пережить объект клиента.

receive(timeout_ms) возвращает Idle, Text, Binary, Pong, Closed либо Error.
Неполный кадр сохраняется между вызовами с абсолютным message_timeout_ms.
Ping получает автоматический Pong, включая Ping между фрагментами.
Control reply может потребовать до io_timeout_ms сверх poll-бюджета.
receive(0) делает одну попытку чтения без ожидания.
Полученный payload следует обработать до следующего receive/connect/abort.

connect_timeout_ms ограничивает TCP connect и HTTP upgrade вместе.
io_timeout_ms ограничивает send, close_timeout_ms — закрытие.
abort выполняет одну попытку native close. После ошибки с сохранённым handle
takeUnclosedHandle явно передаёт его приложению для восстановления через тот
же transport. Библиотека автоматически не повторяет неоднозначный close.

## Протокол и платформы

Проверяются HTTP 101, Upgrade/Connection, точный Sec-WebSocket-Accept и
выбранный subprotocol. Общий decoder проверяет MASK по роли, фрагментацию,
UTF-8, close codes и ограничения размера.

Endpoint задаётся числовым IPv4, портом, HTTP Host, путём и одним
необязательным subprotocol. DNS выполняет приложение. Дополнительные
HTTP-заголовки передаются через WSClientEndpoint::headers.
Служебные WS/framing заголовки защищены от подмены.
Первая версия использует обычный ws://.

Nonce и маски используют BCrypt на Windows, getrandom на Linux,
esp_fill_random на ESP-IDF. На ESP32 приложение обеспечивает активный источник
аппаратной энтропии перед подключением. Другой MCU предоставляет callback
WSClientOptions::random_bytes. Предсказуемого RNG fallback нет.
Адаптеры исходящего соединения добавлены к Windows, Linux, ESP-IDF и lwIP.
Фактические проверки выполнены на платформах ниже.

## Проверка 22.11.2026

[Пример OBS](../examples/ws_client/README.md) использует существующий bounded
JSON. OBS challenge-response authentication и команды находятся в примере.
Один запрос выполняется за раз с проверкой requestId и результата.

| Проверка | Результат |
| --- | --- |
| Windows MSVC, WSClient и пример OBS | PASS |
| Scripted client, общий frame codec обеих ролей, handshake | PASS, три test executable, 837 проверок WSClient |
| OBS Identify, GetVersion, GetStats | PASS, OBS 33.0.1 / obs-websocket 5.7.6 |
| GetStudioModeEnabled → SetStudioModeEnabled с прочитанным значением → Get | PASS, режим остался выключен |
| Выключение WSClient и обычная сборка сервера без WS | PASS |
| Полное отключение server/client в standalone CMake | PASS, interface target |
| Штатное WS-закрытие OBS и освобождение Winsock | PASS |
| ESP32-S3, IDF 5.5.6, client-only с выключенным HTTP-сервером | PASS, compile/link/image |
| ESP32-S3 подключение к OBS на физической плате | PASS, Identify, чтение, setter с readback, штатное закрытие |

Команды из корня репозитория в Developer Command Prompt для MSVC.

    cmake -S examples/ws_client -B local/ws-client-win -G Ninja -DNAWSERVER_WS_CLIENT_TESTS=ON
    cmake --build local/ws-client-win --parallel 4
    ctest --test-dir local/ws-client-win --output-on-failure
    .\local\ws-client-win\nawserver_obs_control.exe --verify-control

[S3 fixture](../examples/ws_client/esp/README.md) содержит статические
буферы RX 2048, handshake 1024, TX 256 байт и не запускает сеть.
Размер его build-only образа — 0x44E00 байт. Он подтверждает линковку,
размер готового OBS-контроллера этим измерением не определялся.

Первая попытка GCC не нашла два файла в общем временном каталоге.
Повтор прошёл с отдельным TMP/TEMP этой сборки.
SDK и пакеты не обновлялись. Сырые журналы и бинарники находятся в
игнорируемом local/.

Источники протокола — [RFC 6455](https://www.rfc-editor.org/rfc/rfc6455.html)
и [OBS WebSocket](https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md).

## Аппаратная проверка S3 · 22.11.2026

Запущен [отдельный runtime fixture](../examples/ws_client/esp_obs/README.md) на Waveshare LCD7.
Один проход после получения IP завершился за 370 мс. OBS вернул код 100 для
GetVersion, GetStats, GetStudioModeEnabled, SetStudioModeEnabled и повторного Get.
Studio mode до и после команды был выключен. Нативный TCP transport успешно остановлен.

| Стадия | Свободная внутренняя RAM, Б | Исторический минимум, Б |
| --- | ---: | ---: |
| Перед connect | 222528 | 218120 |
| После HTTP upgrade | 221460 | 218116 |
| После WS close | 220932 | 214552 |

Последний снимок снят до деструктора WSClient и ещё включает его управляющий объект.
Образ runtime fixture занимает 829296 байт. Большие RX и JSON буферы фиксированы
в приложении, серверный HTTP/WS/SSE код выключен.

Тест записан только в OTA1. После проверки загрузка возвращена в исходный OTA0,
подтверждены его загрузочный адрес и прежнее приложение NaSDeck 0.1.0.
NVS, таблица разделов, bootloader и project SPIFFS не записывались.
Прямой vendor otatool установленного SDK оказался несовместим со своим parttool.
Переключение выполнено через запись одного OTA-сектора с проверенными sequence/CRC,
при сохранении второго валидного OTA-record. Этот сбой относится к служебной
утилите и не является ошибкой WSClient. Сырые данные находятся в игнорируемом local/.
