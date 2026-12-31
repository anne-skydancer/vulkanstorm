// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { sample, report, cppProgress } = require('../ci_codeql_progress.cjs');

test('counts only the action tree, including collected and short-lived children', t => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'ci-codeql-'));
    t.after(() => fs.rmSync(root, { recursive: true, force: true }));
    function processFixture(id, children) {
        const dir = path.join(root, id);
        fs.mkdirSync(path.join(dir, 'task', id), { recursive: true });
        fs.writeFileSync(path.join(dir, 'task', id, 'children'), children);
        fs.writeFileSync(path.join(dir, 'stat'), id + ' (a ) b) S ' + '0 '.repeat(10) + '1 2 3 4 5 6');
        fs.writeFileSync(path.join(dir, 'io'), 'wchar: 1048576\nwrite_bytes: 0\ncancelled_write_bytes: 0\n');
    }
    processFixture('30', '31 32 ');
    processFixture('31', '33 ');
    processFixture('33', '');
    processFixture('40', '');
    // PID 32 exited before sampling.
    assert.deepEqual(sample(30, root), { ticks: 30, bytes: 3145728, disk: 0, processes: 3 });
});

test('reports measured CPU and writes without a fictitious completion percentage', () => {
    const before = { ticks: 25, bytes: 1048576, disk: 0, processes: 1 };
    const after = { ticks: 7125, bytes: 2621440, disk: 0, processes: 3 };
    assert.equal(report(before, after, 100, 60),
        'CodeQL | last 60s | CPU seconds 71.0 | writes incl. pipes (MiB) 1.5 | disk writes (MiB) 0.0 | live processes 3');
    assert.match(report(after, before, 100, 61), /CPU seconds unavailable .*pipes \(MiB\) unavailable/);
});

test('reports the plan and confirmed exits independently while logs are being written', t => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'ci-codeql-'));
    t.after(() => fs.rmSync(root, { recursive: true, force: true }));
    const progress = cppProgress(root);
    const plan = path.join(root, 'extraction_commands.json');
    assert.equal(progress(), '');
    fs.writeFileSync(plan, '[{');
    assert.equal(progress(), '');
    fs.writeFileSync(plan, JSON.stringify([{ arguments: ['private.cpp'] }, { arguments: ['other.cpp'] }]));
    assert.match(progress(), /planned commands 2 .*exits unavailable/);

    const log = path.join(root, 'extractor', 'ab', '12');
    fs.mkdirSync(log, { recursive: true });
    const first = path.join(log, '01.log');
    const second = path.join(log, '02.log');
    const success = '[E 00:57:11 801] Extractor exited successfully\n';
    fs.writeFileSync(first, 'x'.repeat(8192) + '\n' + success);
    fs.writeFileSync(second, 'Extractor exited successfully\n[E 00:57:11 802] Extractor exited suc');
    fs.writeFileSync(path.join(log, '03.log'), '[E 00:57:11 803] Extractor failed\n');
    fs.writeFileSync(path.join(log, 'ignored.txt'), success);
    fs.writeFileSync(path.join(root, 'other.log'), success);
    const one = ' | C++ planned commands 2 | confirmed successful extractor exits 1';
    assert.equal(progress(), one);
    assert.equal(progress(), one);
    fs.appendFileSync(second, 'cessfully\r\n');
    const counts = progress();
    assert.match(counts, /planned commands 2 .*exits 2$/);
    const counters = { ticks: 10, bytes: 42, disk: 10, processes: 2 };
    const line = report(counters, counters, 100, 60, counts);
    assert.match(line, /CPU seconds .*disk writes .*live processes 2 .*planned commands 2 .*exits 2$/);
    assert.doesNotMatch(line, /%|private|[.]cpp/);
});

test('observer does not keep the action alive, change its result or reach child tools', () => {
    const result = spawnSync(process.execPath, ['-e',
        'process.exitCode = process.env.NODE_OPTIONS ? 1 : 19'], {
        cwd: path.resolve(__dirname, '../..'),
        env: { ...process.env, NODE_OPTIONS: '--require=./scripts/ci_codeql_progress.cjs' },
        timeout: 5000,
    });
    assert.equal(result.status, 19, result.stderr.toString());
});
