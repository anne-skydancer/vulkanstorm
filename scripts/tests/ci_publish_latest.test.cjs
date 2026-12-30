// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { createHash } = require('node:crypto');
const publish = require('../ci_publish_latest.cjs');

// The package each platform's build uploads, named as .github/actions/viewer-build names it.
const packages = {
    windows: 'new_Setup.exe',
    linux: 'new-linux.tar.xz',
};

async function fixture(t, options = {}) {
    const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'vulkanstorm-publish-'));
    t.after(() => fs.rm(directory, { recursive: true, force: true }));
    for (const [platform, filename] of Object.entries(packages)) {
        // Match actions/download-artifact's layout for the CI upload paths.
        const config = options.development ? 'RelWithDebInfo' : 'Release';
        const folder = path.join(directory, `${platform}-installer`, platform === 'windows' ? config : '');
        await fs.mkdir(folder, { recursive: true });
        if (options.missing !== platform) {
            await fs.writeFile(path.join(folder, (options.development ? 'Vulkanstorm-Development_' : '') + filename), platform);
        }
    }
    const calls = [];
    const record = name => async args => {
        calls.push({ name, args });
        return { data: { id: calls.length } };
    };
    const repos = Object.fromEntries([
        'deleteReleaseAsset', 'updateReleaseAsset', 'updateRelease',
    ].map(name => [name, record(name)]));
    repos.createRelease = async args => {
        calls.push({ name: 'createRelease', args });
        return { data: { id: calls.length, draft: true } };
    };
    repos.getReleaseByTag = async () => {
        if (options.noRelease) throw Object.assign(new Error('Not found'), { status: 404 });
        return { data: { id: 10, body: options.body || 'Maintainer notes.', prerelease: false, draft: false } };
    };
    repos.compareCommitsWithBasehead = async () => {
        if (options.comparisonError) throw Object.assign(new Error('Comparison failed'), { status: 404 });
        return { data: { status: options.comparison || 'ahead' } };
    };
    repos.listReleaseAssets = () => {};
    repos.listReleases = () => {};
    let publishFailures = options.publishFailures || 0;
    const baseUpdate = repos.updateRelease;
    repos.updateRelease = async args => {
        if (args.draft === false && publishFailures > 0) {
            publishFailures--;
            throw new Error('Publish failed');
        }
        return baseUpdate(args);
    };
    repos.uploadReleaseAsset = async args => {
        if (options.failChecksum && args.name.startsWith('SHA256SUMS.txt')) throw new Error('Upload failed');
        return record('uploadReleaseAsset')(args);
    };
    const github = {
        rest: {
            repos,
            git: {
                getRef: async () => {
                    if (options.noTag) throw Object.assign(new Error('Not found'), { status: 404 });
                    return { data: { object: { sha: 'old' } } };
                },
                updateRef: record('updateRef'),
                createRef: record('createRef'),
            },
        },
        paginate: async fn => fn === repos.listReleases
            ? (options.draftRelease ? [{ id: 55, tag_name: 'windows-latest', draft: true, prerelease: false,
                body: options.body || 'Maintainer notes.' }] : [])
            : [
                { id: 100, name: 'old_Setup.exe' },
                { id: 101, name: 'old-ubuntu24.04.tar.xz' },
                { id: 104, name: 'old-ubuntu-latest.tar.xz' },
                { id: 102, name: 'SHA256SUMS.txt' },
                { id: 103, name: 'manual-notes.txt' },
            ],
    };
    return {
        calls,
        args: { github, directory, core: { info() {} }, channel: publish.channels['windows-latest'],
            context: { repo: { owner: 'anne-skydancer', repo: 'vulkanstorm' }, runId: 200, sha: 'new-sha' } },
    };
}

test('every line gives every platform its own tag', () => {
    assert.deepEqual(Object.fromEntries(Object.values(publish.channels).map(channel => [channel.tag, channel.platforms])), {
        'windows-latest': ['windows'], 'linux-latest': ['linux'],
        'experimental-windows': ['windows'], 'experimental-linux-latest': ['linux'],
        'preview-windows': ['windows'], 'preview-linux-latest': ['linux'],
    });
    // Only windows-latest takes GitHub's Latest badge; experimental and preview are pre-releases.
    const tags = filter => Object.values(publish.channels).filter(filter).map(channel => channel.tag);
    assert.deepEqual(tags(channel => channel.makeLatest), ['windows-latest']);
    assert.deepEqual(tags(channel => !channel.prerelease), ['windows-latest', 'linux-latest']);
});

test('a channel publishes only its own package and checksum before moving its tag', async t => {
    for (const [tag, platform] of [['windows-latest', 'windows'], ['linux-latest', 'linux'], ['experimental-linux-latest', 'linux']]) {
        const name = packages[platform];
        await t.test(tag, async t => {
            const { args, calls } = await fixture(t);
            await publish({ ...args, channel: publish.channels[tag] });
            const uploads = calls.filter(call => call.name === 'uploadReleaseAsset');
            assert.deepEqual(uploads.map(call => call.args.name), [`${name}.upload-200`, 'SHA256SUMS.txt.upload-200']);
            assert.equal(uploads[1].args.data.toString(),
                `${createHash('sha256').update(platform).digest('hex')}  ${name}\n`);
            const tagIndex = calls.findIndex(call => call.name === 'updateRef');
            assert.equal(calls.slice(0, tagIndex).filter(call => call.name === 'updateReleaseAsset').length, 2);
            assert.deepEqual(calls[tagIndex].args, {
                owner: 'anne-skydancer', repo: 'vulkanstorm', ref: `tags/${tag}`, sha: 'new-sha', force: true,
            });
            const release = calls.findLast(call => call.name === 'updateRelease').args;
            assert.match(release.body, new RegExp(`vulkanstorm-${tag}-run:200`));
            assert.match(release.body, /Maintainer notes/);
            assert.equal(release.prerelease, tag.startsWith('experimental-'));
            assert.equal(release.make_latest, tag === 'windows-latest' ? 'true' : 'false');
            assert.ok(!calls.some(call => call.name === 'deleteReleaseAsset' && call.args.asset_id === 103));
            // Superseded packages go only after the new one is live.
            assert.ok(calls.findIndex(call => call.name === 'deleteReleaseAsset' && call.args.asset_id === 100) > tagIndex);
            // Every older package of the release goes, whatever its name (-ubuntu-latest and -ubuntu24.04 before -linux).
            for (const id of [101, 104]) {
                assert.ok(calls.findIndex(call => call.name === 'deleteReleaseAsset' && call.args.asset_id === id) > tagIndex);
            }
        });
    }
});

test('republishes an already published release, so its date and commit follow the build', async t => {
    const { args, calls } = await fixture(t);
    await publish(args);
    const updates = calls.filter(call => call.name === 'updateRelease').map(call => call.args);
    assert.equal(updates.length, 2);
    assert.equal(updates[0].draft, true);
    assert.equal(updates[0].target_commitish, 'new-sha');
    assert.equal(updates[1].draft, false);
    assert.equal(updates[1].target_commitish, 'new-sha');
    assert.equal(updates[1].make_latest, 'true');
    const tagIndex = calls.findIndex(call => call.name === 'updateRef');
    assert.ok(calls.findIndex(call => call.name === 'updateRelease') > tagIndex);
});

test('with downloads hidden, assets and notes are updated but the release stays a draft', async t => {
    for (const options of [{}, { noRelease: true, draftRelease: true }]) {
        const { args, calls } = await fixture(t, options);
        const messages = [];
        await publish({ ...args, hidden: true, core: { info: message => messages.push(message) } });
        const updates = calls.filter(call => call.name === 'updateRelease').map(call => call.args);
        assert.ok(updates.length >= 1);
        assert.ok(updates.every(update => update.draft === true), 'never draft: false');
        assert.ok(updates.every(update => update.make_latest !== 'true'), 'a draft is never made latest');
        assert.match(updates.at(-1).body, /Maintainer notes/);
        assert.match(updates.at(-1).body, /vulkanstorm-windows-latest-run:200/);
        assert.ok(calls.some(call => call.name === 'uploadReleaseAsset'));
        assert.ok(calls.some(call => call.name === 'updateRef'));
        assert.ok(messages.some(message => /downloads are hidden/.test(message)));
    }
});

test('with hidden unset or false, the release is published as before', async t => {
    for (const extra of [{}, { hidden: false }]) {
        const { args, calls } = await fixture(t);
        await publish({ ...args, ...extra });
        const updates = calls.filter(call => call.name === 'updateRelease').map(call => call.args);
        assert.equal(updates.at(-1).draft, false);
    }
});

test('a re-run resumes the draft release a failed republish left behind', async t => {
    const { args, calls } = await fixture(t, { noRelease: true, draftRelease: true });
    await publish(args);
    assert.ok(!calls.some(call => call.name === 'createRelease'));
    const updates = calls.filter(call => call.name === 'updateRelease').map(call => call.args);
    assert.equal(updates.length, 1);
    assert.equal(updates[0].release_id, 55);
    assert.equal(updates[0].draft, false);
    assert.match(updates[0].body, /Maintainer notes/);
});

test('a failing final republish is retried a bounded number of times', async t => {
    const retried = await fixture(t, { publishFailures: 2 });
    await publish({ ...retried.args, retryDelayMs: 0 });
    assert.equal(retried.calls.filter(call => call.name === 'updateRelease' && call.args.draft === false).length, 1);
    const failing = await fixture(t, { publishFailures: 3 });
    await assert.rejects(publish({ ...failing.args, retryDelayMs: 0 }), /Publish failed/);
});

test('a missing package prevents all publication writes for its channel only', async t => {
    const { args, calls } = await fixture(t, { missing: 'linux' });
    await assert.rejects(publish({ ...args, channel: publish.channels['linux-latest'] }), /Expected one linux package/);
    assert.equal(calls.length, 0);
    await publish({ ...args, channel: publish.channels['windows-latest'] });
    assert.ok(calls.some(call => call.name === 'updateRef' && call.args.ref === 'tags/windows-latest'));
});

test('a failed checksum upload leaves the tag and live assets untouched', async t => {
    const { args, calls } = await fixture(t, { failChecksum: true });
    await assert.rejects(publish(args), /Upload failed/);
    assert.deepEqual(calls.map(call => call.name), ['uploadReleaseAsset']);
});

test('late completion of an older run cannot replace a newer publication', async t => {
    const { args, calls } = await fixture(t, { body: '<!-- vulkanstorm-windows-latest-run:201 -->' });
    await publish(args);
    assert.equal(calls.length, 0);
});

test('a newly dispatched build of older source cannot move a tag backwards', async t => {
    const { args, calls } = await fixture(t, { comparison: 'behind' });
    await publish(args);
    assert.equal(calls.length, 0);
});

test('bootstraps a missing release and tag', async t => {
    const { args, calls } = await fixture(t, { noRelease: true, noTag: true, development: true });
    await publish({ ...args, channel: publish.channels['preview-linux-latest'] });
    assert.equal(calls[0].name, 'createRelease');
    assert.equal(calls[0].args.tag_name, 'preview-linux-latest');
    assert.equal(calls[0].args.draft, true);
    assert.equal(calls[0].args.prerelease, true);
    assert.ok(calls.some(call => call.name === 'createRef' && call.args.ref === 'refs/tags/preview-linux-latest'));
    assert.equal(calls.findLast(call => call.name === 'updateRelease').args.draft, false);
});

test('a comparison API failure does not get treated as a missing tag', async t => {
    const { args, calls } = await fixture(t, { comparisonError: true });
    await assert.rejects(publish(args), /Comparison failed/);
    assert.equal(calls.length, 0);
});

test('rerunning the same run replaces its summary without losing maintainer notes', async t => {
    const { args, calls } = await fixture(t, {
        body: '<!-- vulkanstorm-windows-latest-start -->\n<!-- vulkanstorm-windows-latest-run:200 -->\nold summary\n<!-- vulkanstorm-windows-latest-end -->\n\nNotes.',
    });
    await publish(args);
    const body = calls.findLast(call => call.name === 'updateRelease').args.body;
    assert.equal(body.match(/vulkanstorm-windows-latest-start/g).length, 1);
    assert.ok(body.endsWith('Notes.'));
    assert.ok(!body.includes('old summary'));
});

test('a newer run on one channel does not block another', async t => {
    const { args, calls } = await fixture(t, { body: '<!-- vulkanstorm-windows-latest-run:999 -->' });
    await publish({ ...args, channel: publish.channels['linux-latest'] });
    assert.ok(calls.some(call => call.name === 'updateRef' && call.args.ref === 'tags/linux-latest'));
});

test('both Development packages stage as drafts and cannot be exchanged with Standard', async t => {
    for (const [platform, standard, preview] of [['windows', 'windows-latest', 'preview-windows'],
                                                 ['linux', 'linux-latest', 'preview-linux-latest']]) {
        const { args, calls } = await fixture(t, { development: true, noRelease: true, noTag: true });
        await publish({ ...args, channel: publish.channels[preview], hidden: true });
        assert.equal(calls.findLast(call => call.name === 'updateRelease').args.draft, true);
        assert.ok(calls.some(c => c.name === 'uploadReleaseAsset' &&
            c.args.name === `Vulkanstorm-Development_${packages[platform]}.upload-200`));
        await assert.rejects(publish({ ...args, channel: publish.channels[standard] }));
        const other = await fixture(t);
        await assert.rejects(publish({ ...other.args, channel: publish.channels[preview] }));
        assert.equal(other.calls.length, 0);
    }
});

test('planPlatform: each platform workflow plans its own build and tag', () => {
    const { planPlatform } = publish;
    const repository = 'anne-skydancer/vulkanstorm';
    const at = (eventName, ref, platform, inputs) => planPlatform({ eventName, ref, repository, inputs, platform });
    // vkstorm-release pushes publish windows-latest and linux-latest, and nothing else.
    assert.deepEqual([at('push', 'refs/heads/vkstorm-release', 'windows').tag, at('push', 'refs/heads/vkstorm-release', 'linux').tag],
        ['windows-latest', 'linux-latest']);
    assert.throws(() => at('push', 'refs/heads/vkstorm-release', 'linux-lts'));
    assert.equal(at('push', 'refs/heads/vkstorm-release', 'linux').release, true);
    assert.equal(at('workflow_dispatch', 'refs/heads/vkstorm-release', 'linux', { publish: true }).tag, 'linux-latest');
    // canary and devel publish only on a dispatch with publish.
    assert.equal(at('push', 'refs/heads/vkstorm-canary', 'windows').tag, '');
    assert.equal(at('workflow_dispatch', 'refs/heads/vkstorm-canary', 'linux', { publish: 'true' }).tag, 'experimental-linux-latest');
    assert.equal(at('workflow_dispatch', 'refs/heads/vkstorm-devel', 'linux', { publish: true }).tag, 'preview-linux-latest');
    assert.equal(at('workflow_dispatch', 'refs/heads/vkstorm-devel', 'windows', { publish: false }).release, false);
    for (const platform of ['windows', 'linux']) {
        const standard = at('push', 'refs/heads/vkstorm-release', platform);
        const development = at('workflow_dispatch', 'refs/heads/vkstorm-devel', platform, { publish: true });
        assert.deepEqual([standard.release, standard.package], [true, true]);
        assert.deepEqual([development.release, development.package], [false, true]);
        assert.equal(at('push', 'refs/heads/vkstorm-devel', platform).package, false);
        assert.equal(at('pull_request', 'refs/pull/7/merge', platform).package, false);
        assert.equal(at('workflow_dispatch', 'refs/heads/vkstorm-canary', platform, { publish: true }).release, true);
    }
    // Pull requests and other lines never publish; forks never publish.
    const pr = at('pull_request', 'refs/pull/7/merge', 'linux');
    assert.deepEqual([pr.tag, pr.release, pr.entry.platform, pr.entry.compiler], ['', false, 'linux', 'clang']);
    assert.equal(at('pull_request', 'refs/pull/7/merge', 'windows').entry.compiler, 'ClangCL');
    // A line that builds but is not in the publishing `lines` map never publishes.
    assert.equal(at('push', 'refs/heads/vkstorm-vulkan', 'linux').tag, '');
    assert.equal(planPlatform({ eventName: 'push', ref: 'refs/heads/vkstorm-release', repository: 'someone/fork', platform: 'windows' }).tag, '');
    // A tag never builds a Release package or publishes.
    const tagged = at('push', 'refs/tags/v1', 'windows');
    assert.deepEqual([tagged.release, tagged.tag], [false, '']);
    assert.equal(at('push', 'refs/heads/vkstorm-release', 'linux').entry.os, 'ubuntu-latest');
    assert.throws(() => at('push', 'refs/heads/vkstorm-release', 'freebsd'));
});

test('every release update names the tag, so a draft keeps it', async t => {
    // GitHub turns a draft's tag into untagged-<hash> on an update without tag_name.
    for (const [options, extra] of [[{}, {}], [{}, { hidden: true }], [{ noRelease: true, draftRelease: true }, { hidden: true }]]) {
        const { args, calls } = await fixture(t, options);
        await publish({ ...args, ...extra, core: { info() {} } });
        const updates = calls.filter(call => call.name === 'updateRelease').map(call => call.args);
        assert.ok(updates.length >= 1);
        assert.ok(updates.every(update => update.tag_name === 'windows-latest'));
    }
});
