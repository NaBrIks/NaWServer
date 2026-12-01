# Серверный TLS

Включите `NAWSERVER_TLS_SERVER=ON` для самостоятельной сборки CMake либо
`CONFIG_NAWSERVER_TLS_SERVER=y` в ESP-IDF. Для CMake-проекта, вызывающего
`nawserver_add_library`, укажите аргумент `TLS_SERVER`. По умолчанию код TLS
исключён из сборки. Windows/Linux используют установленный пакет Mbed TLS,
Pico SDK предоставляет `pico_mbedtls`. В минимальной сборке ESP-IDF приложение
должно включить SDK-компонент `mbedtls` с поддержкой серверной роли.

На защищённом порту `TlsTransport` принимает TLS 1.2 или выше и передаёт
расшифрованные данные существующему `TcpHttpBackend`. Те же маршруты
работают как HTTPS, WSS и SSE поверх HTTPS. Для обычного HTTP/WS передайте
в `TcpHttpBackend` напрямую нативный транспорт.

```cpp
#include <NaWServer/backends/tcp.h>
#include <NaWServer/backends/tls_transport.h>

// native — запущенный платформенный транспорт.
// Содержимое и длину сертификата и ключа предоставляет приложение.
NaWServer::tcp::TlsTransport tls(native);
NaWServer::tcp::TlsServerOptions tls_options;
tls_options.certificate = {certificate, certificate_size};
tls_options.private_key = {private_key, private_key_size};
const auto configured = tls.configure(tls_options);
if(configured.status != NaWServer::tcp::Status::Ok)
    return false;

NaWServer::TcpOptions options;
options.port = 8443;
NaWServer::TcpHttpBackend backend(tls, options);
// Используйте backend с обычным HttpServer; объекты живут до его остановки.
```

`configure()` разбирает сертификат с цепочкой и проверяет, соответствует
ли ему закрытый ключ без пароля. Размер PEM включает замыкающий
нулевой байт, размер DER — точное число байтов. Клиент проверяет доверие
к CA и имя или IP из SAN. Политика доступа клиента остаётся в приложении
и HTTP middleware.

Для PEM, встроенного в программу как массивы `const char[]`, можно передать
их без вычисления длины:

```cpp
using NaWServer::tcp::TlsCertificateBytes;

tls_options.certificate = TlsCertificateBytes::pem(server_certificate_pem);
tls_options.private_key = TlsCertificateBytes::pem(server_key_pem);
```

Тот же интерфейс принимает байты, которые приложение прочитало в рантайме.
Для PEM добавьте завершающий нулевой байт и учтите его в размере. Для DER
передайте точный размер. Буферы нужны только на время вызова.

Файлы `server.pem` и `server-key.pem` читаются как обычные двоичные файлы.
Сертификат содержит блок `-----BEGIN CERTIFICATE-----` … `-----END CERTIFICATE-----`.
Между строками — Base64. Буквальные обратные слеши из форматированного текста
в файл не входят. Для RSA и ECDSA закладывайте обычный PEM с действующим
серверным сертификатом и соответствующим закрытым ключом. Для цепочки положите
сертификат сервера первым, затем промежуточные сертификаты.

```cpp
#include <NaWServer/backends/tls_transport.h>
#include <fstream>
#include <vector>

using namespace NaWServer::tcp;

std::vector<std::uint8_t> readPem(const char *path)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = file.tellg();
    constexpr std::streamoff max_file_bytes = 32 * 1024; // Лимит приложения.
    if (size <= 0 || size > max_file_bytes) return {};

    std::vector<std::uint8_t> pem(static_cast<std::size_t>(size) + 1, 0);
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(pem.data()), static_cast<std::streamsize>(size)))
        return {};

    return pem; // Последний байт — NUL, требуемый Mbed TLS для PEM.
}

OperationResult reloadPem(TlsTransport &tls, const char *cert_path, const char *key_path)
{
    const auto cert = readPem(cert_path);
    const auto key = readPem(key_path);
    if (cert.empty() || key.empty()) return {Status::InvalidArgument};

    return tls.replaceCredentials({cert.data(), cert.size()}, {key.data(), key.size()});
}

// В задаче управления, пока сервер уже работает:
const auto result = reloadPem(tls, "server.pem", "server-key.pem");
```

При запуске эти же буферы можно передать в `TlsServerOptions` и вызвать
`configure()`. Вместо `std::ifstream` приложение может использовать свой
файловый API. NaWServer получает только байты.

После запуска вызов `tls.replaceCredentials(certificate, private_key)` проверяет
новую пару до публикации. При ошибке сервер продолжает использовать текущую.
Новые TCP-соединения используют новую пару, открытые сессии и начатые
рукопожатия сохраняют свою. Предыдущая пара освобождается с последней
использующей её сессией. Пока она занята, повторная замена возвращает
`Status::WouldBlock`. Разбор и проверку вызывайте из задачи управления: они
синхронны и на время работы занимают общий TLS-мьютекс.

По умолчанию лимит — 4 сессии, из них максимум 1 незавершённое рукопожатие,
с таймаутом 3 секунды. Предел сессий на транспорт — 16. TLS-контекст создаётся
при приёме соединения и освобождается при закрытии. Если свободного места нет,
новый сокет закрывается до HTTP. Установленные HTTPS, WSS и SSE-соединения
учитываются в общем лимите. Пулы HTTP и настройки Mbed TLS в SDK управляют
разными буферами.

Серверный TLS работает в режиме прямой передачи. Для защищённого транспорта
оставьте `TcpOptions::transmission.enabled` выключенным: повтор TLS-записи
должен выполнить тот же владелец, сохраняя буфер и длину. В обычном режиме
закрытие по возможности отправляет `close_notify` перед закрытием сокета.
Остановите SSE и сервер до уничтожения транспорта.

Изолированный тест находится в `tests/tls_server`. Он запускает listener
на свободном loopback-порту, делает собственные временные сертификаты и
использует обычные протоколы HTTPS, WSS и SSE.

На Windows используйте настроенный C++ shell с CMake, Ninja, OpenSSL и Node.js,
в котором доступны `tls.getCACertificates()` и `tls.setDefaultCACertificates()`.

```powershell
cmake -S tests/tls_server -B local/tls-server/plain -G Ninja
cmake --build local/tls-server/plain
cmake -S tests/tls_server -B local/tls-server/secure -G Ninja -DNAWSERVER_TLS_SERVER=ON
cmake --build local/tls-server/secure
node tests/tls_server/smoke.mjs local/tls-server/plain/nawserver_tls_test_server.exe local/tls-server/secure/nawserver_tls_test_server.exe
```

Если пакет Mbed TLS лежит вне пути поиска CMake, передайте его префикс
через `CMAKE_PREFIX_PATH` при конфигурировании `secure`. Третий аргумент
скрипта задаёт путь к OpenSSL, если его нет в PATH. Для проверки одного HTTP/WS
достаточно указать исполняемый файл `plain`.
