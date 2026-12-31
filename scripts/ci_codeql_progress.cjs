// SPDX-License-Identifier: GPL-3.0-or-later
// Loaded by the sequential analysis step on the Linux runner.
'use strict';

const { execFileSync } = require('node:child_process');
const { closeSync, fstatSync, openSync, readFileSync, readdirSync, readSync, writeSync } = require('node:fs');
const { join } = require('node:path');
const { isMainThread, Worker, workerData } = require('node:worker_threads');

// Include CPU and writes from children collected by their parents between samples.
// A worker may exit while its counters are being read. Never report a negative delta.
function sample(pid = process.pid, root = '/proc') {
    let ticks = 0, bytes = 0, disk = 0, processes = 0;
    const pending = new Set([String(pid)]);
    for (const id of pending) {
        const path = `${root}/${id}`;
        try {
            const stat = readFileSync(path + '/stat', 'utf8');
            // comm can contain spaces and parentheses. The first field after it is #3.
            const fields = stat.slice(stat.lastIndexOf(')') + 2).split(' ');
            const io = readFileSync(path + '/io', 'utf8');
            ticks += fields.slice(11, 15).reduce((sum, value) => sum + Number(value), 0);
            // wchar counts writes including pipes. Filesystems can defer or omit disk accounting.
            bytes += Number(io.match(/^wchar:\s*(\d+)/m)[1]);
            disk += Number(io.match(/^write_bytes:\s*(\d+)/m)[1]);
            processes++;
            for (const thread of readdirSync(path + '/task')) {
                const children = readFileSync(`${path}/task/${thread}/children`, 'utf8');
                for (const child of children.match(/\d+/g) || []) pending.add(child);
            }
        } catch (error) {
            if (!['ENOENT', 'ESRCH'].includes(error.code)) throw error;
        }
    }
    if (!processes) throw new Error('No process counters available');
    return { ticks, bytes, disk, processes };
}

// A chatty log can be large. Only inspect the end, and never print its contents.
function exitedSuccessfully(file) {
    const fd = openSync(file, 'r');
    try {
        const tail = Buffer.alloc(256);
        const offset = Math.max(0, fstatSync(fd).size - tail.length);
        const bytes = readSync(fd, tail, 0, tail.length, offset);
        return /^\[E \d{2}:\d{2}:\d{2} \d+\] Extractor exited successfully\r?$/m.test(tail.toString('utf8', 0, bytes));
    } finally {
        closeSync(fd);
    }
}

// CodeQL 2.27.7 writes the command list before extraction, then nested
// per-invocation logs. Retries and partial extractions can make these counts
// differ. Neither count measures work remaining in the whole analysis.
function cppProgress(logDir) {
    let planned;
    const confirmed = new Set();
    return () => {
        try {
            if (planned === undefined) {
                const commands = JSON.parse(readFileSync(join(logDir, 'extraction_commands.json'), 'utf8'));
                if (!Array.isArray(commands)) return '';
                planned = commands.length;
            }
            const plan = ` | C++ planned commands ${planned}`;
            let files;
            try {
                files = readdirSync(join(logDir, 'extractor'), { recursive: true, withFileTypes: true });
            } catch {
                return plan + ' | successful extractor exits unavailable';
            }
            for (const entry of files) {
                if (!entry.isFile() || !entry.name.endsWith('.log')) continue;
                const file = join(entry.parentPath, entry.name);
                if (confirmed.has(file)) continue;
                try {
                    if (exitedSuccessfully(file)) confirmed.add(file);
                } catch {
                    // A disappearing or unreadable file proves no exit. Retry next minute.
                }
            }
            return plan + ` | confirmed successful extractor exits ${confirmed.size}`;
        } catch {
            // The plan may not exist yet, or may still be written.
            return '';
        }
    };
}

function report(previous, current, hz, seconds, progress = '') {
    const delta = (key, divisor) => current[key] < previous[key] ? 'unavailable'
        : ((current[key] - previous[key]) / divisor).toFixed(1);
    return `CodeQL | last ${seconds}s | CPU seconds ${delta('ticks', hz)}` +
        ` | writes incl. pipes (MiB) ${delta('bytes', 1048576)}` +
        ` | disk writes (MiB) ${delta('disk', 1048576)} | live processes ${current.processes}` + progress;
}

function monitor() {
    const hz = Number(execFileSync('getconf', ['CLK_TCK'], { timeout: 5000 }));
    const temp = process.env.CODEQL_ACTION_TEMP || process.env.RUNNER_TEMP;
    const progress = temp ? cppProgress(join(temp, 'codeql_databases', 'cpp', 'log')) : () => '';
    let previous = sample(), start = performance.now();
    // Write directly so synchronous work on the action's main thread cannot delay output.
    writeSync(1, 'CodeQL | reporting process tree activity every 60s\n');
    setInterval(() => {
        const current = sample(), now = performance.now();
        writeSync(1, report(previous, current, hz, Math.round((now - start) / 1000), progress()) + '\n');
        previous = current;
        start = now;
    }, 60000);
}

if (!isMainThread && workerData === 'codeql-progress') {
    monitor();
} else if (isMainThread && process.env.NODE_OPTIONS === '--require=./scripts/ci_codeql_progress.cjs') {
    // Limit the observer to the action itself. It must never hold up or fail the action.
    delete process.env.NODE_OPTIONS;
    try {
        const observer = new Worker(__filename, { workerData: 'codeql-progress', execArgv: [] });
        observer.on('error', () => console.log('CodeQL activity reporting unavailable'));
        observer.unref();
    } catch {
        console.log('CodeQL activity reporting unavailable');
    }
}

module.exports = { sample, report, cppProgress };
