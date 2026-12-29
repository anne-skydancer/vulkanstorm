// SPDX-License-Identifier: GPL-3.0-or-later
// Loopback only. Report which HTTP version actually carried each request.
import http from "node:http";
import https from "node:https";
import http2 from "node:http2";
import { readFileSync } from "node:fs";

const tls = { key: readFileSync("key.pem"), cert: readFileSync("cert.pem"), allowHTTP1: true };
const dual = http2.createSecureServer(tls, respond);
const servers = [dual, https.createServer(tls, respond), http2.createSecureServer(tls, respond),
                 http.createServer(respond)];

// Keep one request active. Complete the other only when both arrived,
// so the client can cancel or stop without relying on fixed sleeps.
const pairs = new Map();
const writes = new Set();
function pair(req, res) {
    const [_, name, role] = req.url.split("/");
    const streams = pairs.get(name) ?? {};
    streams[role] = { session: req.stream?.session, res };
    pairs.set(name, streams);
    if (streams.hold && streams.check) {
        pairs.delete(name);
        const shared = streams.hold.session && streams.hold.session === streams.check.session;
        streams.check.res.end(shared ? "shared" : "separate");
    }
}

function respond(req, res) {
    const version = req.httpVersionMajor === 2 ? "h2" : "h1";
    if (req.headers.upgrade || req.headers["http2-settings"]) throw Error("Unexpected upgrade");
    if (version === "h2" && (req.headers.connection || req.headers["keep-alive"])) throw Error("Connection header");
    let body = "";
    req.on("data", chunk => body += chunk);
    req.on("end", () => {
        if (req.method === "POST" && body !== "TEST") throw Error("POST body changed");
        if (req.url.startsWith("/write/")) {
            const key = req.socket.localPort + req.url;
            const expected = ["POST", "PUT", "PATCH"].includes(req.method) ? "TEST" : "";
            if (writes.has(key) || req.url !== "/write/" + req.method || body !== expected)
                throw Error("Duplicate or altered write");
            writes.add(key);
            res.end(version);
        } else if (req.url.startsWith("/cancel/") || req.url.startsWith("/stop/")) {
            pair(req, res);
        } else if (req.url === "/redirect") {
            res.writeHead(302, { location: "https://127.0.0.1:" + dual.address().port + "/landed" });
            res.end();
        } else if (req.url === "/range" || req.url === "/wrong") {
            if (req.headers.range !== "bytes=4-7") throw Error("Missing byte range");
            const bytes = req.url === "/range" ? "4-7" : "5-8";
            res.writeHead(206, { "content-range": "bytes " + bytes + "/12" });
            res.end(version + "ok");
        } else {
            res.end(version);
        }
    });
}

for (const server of servers) await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
console.log(servers.map(server => server.address().port).join(" "));
process.stdin.resume();
process.stdin.on("end", () => servers.forEach(server => server.close()));
