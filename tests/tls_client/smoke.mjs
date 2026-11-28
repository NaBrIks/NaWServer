// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

import assert from "node:assert/strict";
import { execFile, execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { once } from "node:events";
import { mkdir, mkdtemp, readFile, rm, rmdir, writeFile } from "node:fs/promises";
import { createServer as createHttp } from "node:http";
import { createServer as createHttps } from "node:https";
import { createServer as createTcp } from "node:net";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";

const address = "127.0.0.1";
const expectedName = "ws.fixture.test";
const timeout = 5000;
const invoke = promisify(execFile);
const [plainPath, securePath, openssl = "openssl"] = process.argv.slice(2);

async function runClient(executable, port, args, expectedError) {
    const command = invoke(resolve(executable), [String(port), ...args], { timeout, windowsHide: true });
    if (expectedError) {
        await assert.rejects(command, error => {
            assert.equal(error.code, 4, `Unexpected probe exit: ${error.stdout} ${error.stderr}`);
            assert.match(error.stdout, new RegExp(`^CONNECT_ERROR ${expectedError} -?[0-9]+\\s*$`));
            return true;
        });
    } else {
        assert.equal((await command).stdout.trim(), "OK");
    }
}

function packet(opcode, payload) {
    const header = Buffer.alloc(payload.length < 126 ? 2 : 4);
    header[0] = 0x80 | opcode;
    if (header.length === 2) {
        header[1] = payload.length;
    } else {
        header[1] = 126;
        header.writeUInt16BE(payload.length, 2);
    }
    return Buffer.concat([header, payload]);
}

function echo(connection, initial, errors) {
    let input = Buffer.alloc(0);
    function consume(chunk) {
        try {
            input = Buffer.concat([input, chunk]);
            while (input.length >= 2) {
                assert.equal(input[0] >> 4, 8, "fixture uses one final frame at a time");
                const opcode = input[0] & 15;
                assert.ok(input[1] & 128, "client frame is masked");

                let size = input[1] & 127;
                let start = 2;
                if (size === 126) {
                    if (input.length < 4) return;
                    size = input.readUInt16BE(2);
                    start = 4;
                }
                assert.ok((input[1] & 127) !== 127 && size <= 20000, "fixture message bound");

                const end = start + 4 + size;
                if (input.length < end) return;
                const mask = input.subarray(start, start + 4);
                const payload = Buffer.from(input.subarray(start + 4, end));
                input = input.subarray(end);
                for (let index = 0; index < size; ++index) payload[index] ^= mask[index % 4];

                if (opcode === 8) {
                    assert.equal(payload.readUInt16BE(), 1000);
                    connection.end(packet(8, payload));
                    return;
                }
                assert.ok(opcode === 1 || opcode === 2 || opcode === 9);
                connection.write(packet(opcode === 9 ? 10 : opcode, payload));
            }
        } catch (error) {
            errors.push(error);
            connection.destroy();
        }
    }

    connection.on("data", consume);
    if (initial.length) consume(initial);
}

async function withServer(listener, probe) {
    const sockets = new Set();
    listener.on("connection", connection => {
        sockets.add(connection);
        connection.once("close", () => sockets.delete(connection));
    });
    try {
        listener.listen(0, address);
        await once(listener, "listening");
        const { port } = listener.address();
        assert.ok(port > 0 && port !== 443);
        await probe(port);
    } finally {
        for (const connection of sockets) connection.destroy();
        await new Promise((resolveClose, reject) => {
            listener.close(error => error ? reject(error) : resolveClose());
        });
    }
}

async function withEcho(options, probe) {
    const listener = options ? createHttps(options) : createHttp();
    const upgrades = [];
    const errors = [];
    listener.on("upgrade", (request, connection, initial) => {
        connection.on("error", () => {}); // Failed test clients deliberately close sockets.
        try {
            assert.equal(request.url, "/echo");
            assert.equal(request.headers.upgrade?.toLowerCase(), "websocket");
            assert.equal(request.headers["sec-websocket-version"], "13");
            const key = request.headers["sec-websocket-key"];
            assert.equal(Buffer.from(key, "base64").length, 16);
            const peerKey = connection.getPeerX509Certificate?.()?.publicKey;
            upgrades.push({
                protocol: connection.getProtocol?.(),
                servername: connection.servername,
                identity: connection.getPeerCertificate?.()?.subject?.CN,
                authorized: connection.authorized,
                keyType: peerKey?.asymmetricKeyType,
                keyBits: peerKey?.asymmetricKeyDetails?.modulusLength,
            });

            const accept = createHash("sha1").update(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest("base64");
            connection.write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n" +
                "Sec-WebSocket-Accept: " + accept + "\r\n\r\n");
            echo(connection, initial, errors);
        } catch (error) {
            errors.push(error);
            connection.destroy();
        }
    });
    await withServer(listener, port => probe(port, upgrades));
    assert.equal(errors.length, 0, errors[0]?.stack);
}

async function withCredentials(probe) {
    const local = fileURLToPath(new URL("../../local/tls-client/", import.meta.url));
    await mkdir(local, { recursive: true });
    const directory = await mkdtemp(join(local, "fixture-"));
    const created = new Set();
    const path = name => {
        const file = join(directory, name);
        created.add(file);
        return file;
    };
    const run = (...args) => execFileSync(openssl, args, { timeout, windowsHide: true, cwd: directory, stdio: "pipe" });
    try {
        const config = path("openssl.cnf");
        await writeFile(config, [
            "[req]",
            "distinguished_name = dn",
            "[dn]",
            "[ca]",
            "basicConstraints = critical,CA:TRUE",
            "keyUsage = critical,keyCertSign,cRLSign",
            "[server]",
            "basicConstraints = critical,CA:FALSE",
            "keyUsage = critical,digitalSignature",
            "extendedKeyUsage = serverAuth",
            "subjectAltName = DNS:" + expectedName,
            "[client]",
            "basicConstraints = critical,CA:FALSE",
            "keyUsage = critical,digitalSignature",
            "extendedKeyUsage = clientAuth",
        ].join("\n") + "\n");

        const ec = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes", "-sha256"];
        function root(name) {
            const cert = path(name + ".pem");
            const key = path(name + ".key");
            run("req", "-x509", ...ec, "-config", config, "-extensions", "ca", "-subj", "/CN=" + name,
                "-days", "2", "-keyout", key, "-out", cert);
            return { cert, key };
        }

        const trust = root("loopback-fixture-ca");
        const unknown = root("unknown-fixture-ca");

        function issue(role, name, serial) {
            const cert = path(role + ".pem");
            const key = path(role + ".key");
            const csr = path(role + ".csr");
            const keyOptions = role === "client" ? ["-newkey", "rsa:2048", "-nodes", "-sha256"] : ec;
            run("req", "-new", ...keyOptions, "-config", config, "-subj", "/CN=" + name,
                "-keyout", key, "-out", csr);
            run("x509", "-req", "-in", csr, "-CA", trust.cert, "-CAkey", trust.key, "-set_serial", serial,
                "-days", "2", "-sha256", "-extfile", config, "-extensions", role, "-out", cert);
            return { cert, key };
        }

        await probe(trust.cert, unknown.cert, issue("server", expectedName, "2"), issue("client", "fixture client", "3"));
    } finally {
        for (const file of created) await rm(file, { force: true });
        await rmdir(directory);
    }
}

assert.ok(plainPath, "usage: node smoke.mjs <client-off> [<client-on> [openssl]]");
await withEcho(null, async (port, upgrades) => {
    await runClient(plainPath, port, []);
    if (securePath) await runClient(securePath, port, []);
    assert.equal(upgrades.length, securePath ? 2 : 1);
});
console.log("PASS plain WS echo and close with TLS OFF" + (securePath ? " and in plain mode with TLS ON" : ""));

if (securePath) {
    await withCredentials(async (trusted, unknown, server, client) => {
        const tls = { cert: await readFile(server.cert), key: await readFile(server.key) };
        await withEcho(tls, async (port, upgrades) => {
            await runClient(securePath, port, [expectedName, unknown], "TLS");
            await runClient(securePath, port, ["wrong.fixture.test", trusted], "TLS");
            assert.equal(upgrades.length, 0, "certificate failures happen before HTTP upgrade");
            console.log("PASS wrong CA and hostname rejected before WebSocket upgrade");

            await runClient(securePath, port, [expectedName, trusted]);
            assert.equal(upgrades.length, 1);
            assert.equal(upgrades[0].servername, expectedName);
            console.log("PASS verified WSS, SNI, three 20 kB binary echoes, ping/pong and close");
        });

        await withServer(createTcp(connection => connection.on("error", () => {})), async port => {
            await runClient(securePath, port, [expectedName, trusted], "TIMEOUT");
            console.log("PASS stalled TLS handshake obeys the connect deadline");
        });

        const mutual = { ...tls, ca: await readFile(trusted), requestCert: true, rejectUnauthorized: true,
            minVersion: "TLSv1.2" };
        await withEcho(mutual, async (port, upgrades) => {
            await runClient(securePath, port, [expectedName, trusted, client.cert, client.key]);
            assert.equal(upgrades.length, 1);
            assert.deepEqual(upgrades[0], {
                protocol: "TLSv1.2",
                servername: expectedName,
                identity: "fixture client",
                authorized: true,
                keyType: "rsa",
                keyBits: 2048,
            });
            console.log("PASS WSS with TLS 1.2 and a verified RSA-2048 client certificate");
        });
    });
}
