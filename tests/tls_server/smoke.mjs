// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import { mkdir, mkdtemp, readFile, rm, rmdir, writeFile } from "node:fs/promises";
import { get as getHttp } from "node:http";
import { get as getHttps } from "node:https";
import { createConnection } from "node:net";
import { setTimeout as delay } from "node:timers/promises";
import { join, resolve } from "node:path";
import { createInterface } from "node:readline";
import { getCACertificates, setDefaultCACertificates } from "node:tls";
import { fileURLToPath } from "node:url";

const timeout = 5000;
const address = "127.0.0.1";
const healthBody = "tls-fixture-ready";
const [plainExecutable, tlsExecutable, openssl = "openssl"] = process.argv.slice(2);

function withDeadline(promise, label) {
    let timer;
    const expiry = new Promise((_, reject) => {
        timer = setTimeout(() => reject(new Error(label + " timed out")), timeout);
    });
    return Promise.race([promise, expiry]).finally(() => clearTimeout(timer));
}

async function testServer(executable, args, probe) {
    const server = spawn(resolve(executable), args, { stdio: ["pipe", "pipe", "inherit"] });
    const exit = once(server, "exit");
    const lines = createInterface({ input: server.stdout });
    const ready = Promise.race([
        once(lines, "line").then(([line]) => {
            const match = /^PORT ([0-9]+)$/.exec(line);
            assert.ok(match, "unexpected startup output: " + line);
            const port = Number(match[1]);
            assert.ok(port > 0 && port <= 65535 && port !== 443);
            return port;
        }),
        exit.then(([code]) => {
            throw new Error("server exited before listening: " + code);
        }),
    ]);
    server.stdin.on("error", () => {}); // Startup exit is reported through the child process.
    try {
        const port = await withDeadline(ready, "server startup");
        const command = async action => {
            const reply = once(lines, "line");
            server.stdin.write(action + "\n");
            const [line] = await withDeadline(reply, "certificate replacement: " + action);
            const match = /^REPLACE (OK|BUSY|REJECTED)$/.exec(line);
            assert.ok(match, "unexpected replacement output: " + line);
            return match[1];
        };
        await probe(port, command);
    } finally {
        lines.close();
        server.stdin.end();
        try {
            const [code, signal] = await withDeadline(exit, "server shutdown");
            assert.equal(signal, null, "fixture killed by signal");
            assert.equal(code, 0, "fixture clean shutdown");
        } catch (error) {
            if (server.exitCode === null && server.signalCode === null) server.kill();
            throw error;
        }
    }
}

function readResponse(get, port, path, options, onData) {
    return new Promise((resolve, reject) => {
        const chunks = [];
        const request = get({ host: address, port, path, agent: false, ...options }, response => {
            response.on("error", reject);
            const peerKey = response.socket.getPeerX509Certificate?.()?.publicKey;
            const result = { status: response.statusCode, headers: response.headers, peerKey };
            response.setEncoding("utf8");
            response.on("data", text => {
                chunks.push(text);
                const body = chunks.join("");
                if (onData?.(body)) {
                    resolve({ ...result, body });
                    response.destroy();
                }
            });
            response.on("end", () => {
                resolve({ ...result, body: chunks.join("") });
            });
        });
        request.setTimeout(timeout, () => request.destroy(new Error(path + " timed out")));
        request.on("error", reject);
    });
}

async function duringStalledHandshake(port, probe) {
    const raw = createConnection({ host: address, port });
    const closed = once(raw, "close");
    // The peer intentionally never sends a ClientHello.
    try {
        await withDeadline(once(raw, "connect"), "stalled peer connect");
        await delay(50);
        await probe();
        assert.equal(raw.destroyed, false, "echo completed before stalled handshake expired");
        await withDeadline(closed, "stalled peer expiration");
    } finally {
        raw.destroy();
    }
}

async function echo(port, secure, beforeClose) {
    const socket = new WebSocket((secure ? "wss" : "ws") + "://" + address + ":" + port + "/ws");
    socket.binaryType = "arraybuffer";
    const failed = new Promise((_, reject) => {
        socket.addEventListener("error", event => reject(event.error ?? new Error("WebSocket failed")));
    });
    function next(event) {
        return new Promise(resolve => socket.addEventListener(event, resolve, { once: true }));
    }
    function receive(event) {
        return withDeadline(Promise.race([next(event), failed]), "WebSocket " + event);
    }

    try {
        await receive("open");
        const verifyTextEcho = async text => {
            const textEcho = receive("message");
            socket.send(text);
            assert.equal((await textEcho).data, text);
        };
        await verifyTextEcho("fixture echo");

        // A binary message larger than one maximum TLS record.
        const payload = Buffer.alloc(20000);
        for (let i = 0; i < payload.length; ++i) payload[i] = i % 251;
        const verifyBinaryEcho = async () => {
            const binaryEcho = receive("message");
            socket.send(payload);
            assert.deepEqual(Buffer.from((await binaryEcho).data), payload);
        };
        if (secure) await duringStalledHandshake(port, verifyBinaryEcho);
        else await verifyBinaryEcho();
        if (beforeClose) await beforeClose(verifyTextEcho);

        const closed = receive("close");
        socket.close(1000);
        const result = await closed;
        assert.equal(result.code, 1000);
        assert.ok(result.wasClean, "WebSocket close handshake");
    } finally {
        if (socket.readyState < WebSocket.CLOSING) socket.close();
    }
}

async function plainProbe(port) {
    const result = await withDeadline(readResponse(getHttp, port, "/health", {}), "HTTP GET");
    assert.equal(result.status, 200);
    assert.equal(result.body, healthBody);
    console.log("PASS HTTP GET, TLS flag off");
    await echo(port, false);
    console.log("PASS WS echo (text, 20,000-byte binary, close), TLS flag off");
}

async function verifyHttps(port, ca, expectedKey = "ec") {
    const response = await withDeadline(readResponse(getHttps, port, "/health", { ca }), "HTTPS GET");
    assert.equal(response.status, 200);
    assert.equal(response.body, healthBody);
    assert.equal(response.peerKey?.asymmetricKeyType, expectedKey);
    if (expectedKey === "rsa") assert.equal(response.peerKey.asymmetricKeyDetails.modulusLength, 2048);
}

async function replaceWhileConnected(port, command, ca, nextCa, verifyTextEcho) {
    assert.equal(await command("bad-pair"), "REJECTED");
    await verifyHttps(port, ca);
    console.log("PASS mismatched key rejected, old credentials still serve");

    assert.equal(await command("next"), "OK");
    await verifyHttps(port, nextCa, "rsa");
    await assert.rejects(
        withDeadline(readResponse(getHttps, port, "/health", { ca }), "retired certificate"),
        { code: "UNABLE_TO_VERIFY_LEAF_SIGNATURE" },
    );
    await verifyTextEcho("same WebSocket after certificate change");
    assert.equal(await command("previous"), "BUSY");
    console.log("PASS HTTPS uses replacement RSA-2048 PEM and CA, existing WSS survives, next replacement waits");
}

async function restoreAfterClose(port, command, ca) {
    const deadline = Date.now() + timeout;
    while (Date.now() < deadline) {
        const status = await command("previous");
        if (status === "OK") {
            await verifyHttps(port, ca);
            console.log("PASS another replacement after prior WSS closes");
            return;
        }
        assert.equal(status, "BUSY");
        await delay(25);
    }
    assert.fail("retired credentials were not released after WSS close");
}

async function secureProbe(port, command, ca, nextCa) {
    await assert.rejects(
        withDeadline(readResponse(getHttps, port, "/health", {}), "untrusted certificate"),
        { code: "UNABLE_TO_VERIFY_LEAF_SIGNATURE" },
    );
    await assert.rejects(
        withDeadline(readResponse(getHttps, port, "/health", { ca, servername: "wrong.example" }), "wrong name"),
        { code: "ERR_TLS_CERT_ALTNAME_INVALID" },
    );
    console.log("PASS certificate rejection (untrusted CA, wrong name)");

    await verifyHttps(port, ca);
    console.log("PASS HTTPS GET with EC PEM and CA verification");

    const originalRoots = getCACertificates("default");
    setDefaultCACertificates([...originalRoots, ca]);
    try {
        await echo(port, true, verifyTextEcho => replaceWhileConnected(port, command, ca, nextCa, verifyTextEcho));
    } finally {
        setDefaultCACertificates(originalRoots);
    }
    console.log("PASS WSS echo (text, 20,000-byte binary, close) with stalled TLS peer");
    await restoreAfterClose(port, command, ca);

    const event = await withDeadline(
        readResponse(getHttps, port, "/events", { ca }, text => text.includes("\n\n")),
        "SSE event",
    );
    assert.equal(event.status, 200);
    assert.match(event.headers["content-type"], /^text\/event-stream\b/);
    assert.match(event.body, /^event: probe$/m);
    assert.match(event.body, /^id: 1$/m);
    assert.match(event.body, /^data: tls-fixture-event$/m);
    console.log("PASS SSE over HTTPS");
}

async function withCertificates(probe) {
    const local = fileURLToPath(new URL("../../local/tls-server/", import.meta.url));
    await mkdir(local, { recursive: true });
    const directory = await mkdtemp(join(local, "fixture-"));
    const configuration = join(directory, "openssl.cnf");
    const credentialFiles = ["ca.key", "ca.pem", "server.key", "server.csr", "server.pem"];
    const paths = name => Object.fromEntries(credentialFiles.map(file => [file, join(directory, name + "-" + file)]));
    const run = (...args) => execFileSync(openssl, args, { timeout, windowsHide: true, stdio: "pipe", cwd: directory });

    try {
        await writeFile(configuration, [
            "[req]",
            "distinguished_name = dn",
            "[dn]",
            "[ca]",
            "basicConstraints = critical,CA:TRUE",
            "keyUsage = critical,keyCertSign,cRLSign",
            "subjectKeyIdentifier = hash",
            "[server]",
            "basicConstraints = critical,CA:FALSE",
            "keyUsage = critical,digitalSignature",
            "extendedKeyUsage = serverAuth",
            "subjectAltName = IP:127.0.0.1",
        ].join("\n") + "\n");
        async function credentials(name) {
            const files = paths(name);
            const key = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes", "-sha256"];
            run("req", "-x509", ...key, "-config", configuration, "-extensions", "ca",
                "-subj", "/CN=NaWServer Test Root " + name, "-days", "2",
                "-keyout", files["ca.key"], "-out", files["ca.pem"]);
            const subject = ["-config", configuration, "-subj", "/CN=NaWServer Loopback", "-out", files["server.csr"]];
            if (name === "replacement") {
                run("genrsa", "-traditional", "-out", files["server.key"], "2048");
                const pem = await readFile(files["server.key"], "utf8");
                assert.ok(pem.startsWith("-----BEGIN RSA PRIVATE KEY-----"), "PKCS#1 PEM fixture");
                run("req", "-new", "-sha256", "-key", files["server.key"], ...subject);
            } else {
                run("req", "-new", ...key, "-keyout", files["server.key"], ...subject);
            }
            run("x509", "-req", "-in", files["server.csr"], "-CA", files["ca.pem"], "-CAkey", files["ca.key"],
                "-set_serial", "2", "-days", "2", "-sha256", "-extfile", configuration, "-extensions", "server",
                "-out", files["server.pem"]);
            return { pair: [files["server.pem"], files["server.key"]], ca: await readFile(files["ca.pem"], "utf8") };
        }

        await probe(await credentials("original"), await credentials("replacement"));
    } finally {
        for (const path of [configuration, ...Object.values(paths("original")), ...Object.values(paths("replacement"))])
            await rm(path, { force: true });
        await rmdir(directory);
    }
}

assert.ok(plainExecutable, "usage: node smoke.mjs <plain-server> [<tls-server> [openssl]]");
await testServer(plainExecutable, [], plainProbe);
if (tlsExecutable) {
    await withCertificates((original, next) =>
        testServer(tlsExecutable, [...original.pair, ...next.pair],
            (port, command) => secureProbe(port, command, original.ca, next.ca)),
    );
}
