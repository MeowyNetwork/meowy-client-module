// node --test observer/supervisor/status.test.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import { statusRuns, statusResult, connectedSeconds, joinCluster, a2sFields, steamId64, steamIdsOf } from './supervisor.mjs';

test('SteamID64s for the presence check: valid ids connected 10 min+, once each', () => {
  assert.equal(steamId64('STEAM_0:1:1234'), '76561197960268197');
  assert.equal(steamId64('STEAM_1:0:7'), '76561197960265742');
  assert.equal(steamId64('STEAM_ID_LAN'), null);
  const table = [
    '# userid name uniqueid connected ping loss state',
    '#  2 "Old" STEAM_0:1:1234 1:00:00 50 0 active',
    '#  3 "New" STEAM_0:0:99 5:00 50 0 active',
    '#  4 "Lan" STEAM_ID_LAN 1:00:00 50 0 active',
    '#  5 "Dup" STEAM_0:1:1234 1:00:00 50 0 active',
    '#  6 "Joining" STEAM_0:0:5 spawning',
  ].join('\n');
  assert.deepEqual(steamIdsOf(statusRuns(table)), ['76561197960268197']);
});

// One `status` table as the GMod client prints it, with these pings for four
// accounts, a bot, and a fifth account only in some runs.
function table(pings, withLate) {
  const rows = [
    `#      2 "Idle One"          STEAM_0:1:111   2:03:04     ${pings[0]}    0 active`,
    `#      3 "Idle \\"Two\\""     STEAM_0:0:222   2:03:04     ${pings[1]}    0 active`,
    `#      4 "Real"              STEAM_0:1:333     45:10     ${pings[2]}    0 active`,
    `#      5 "Far"               STEAM_0:0:444     12:00     ${pings[3]}    2 active`,
    `#      6 "Bot01"             BOT                                     active`,
  ];
  if (withLate) rows.push('#      7 "Late"              STEAM_0:1:555      0:30     40    0 active');
  return ['hostname: Some Server', 'players : 5 humans, 1 bots (32 max)', '# userid name                uniqueid            connected ping loss state', ...rows, 'Lua Started!'].join('\n');
}

test('status tables: accounts present in most runs are judged; flat low pings counted', () => {
  const text = Array.from({ length: 20 }, (_, i) => table([5, 6 + (i % 2), 30 + (i % 9), 9 + (i % 4)], i > 14)).join('\nsome other line\n');
  const runs = statusRuns(text);
  assert.equal(runs.length, 20);
  assert.equal(runs[0].bots, 1);
  const r = statusResult(runs);
  assert.deepEqual(
    { mode: r.mode, players: r.players, judged: r.judged, flat: r.flat, samples: r.samples, badIds: r.badIds },
    { mode: 'status', players: 5, judged: 4, flat: 2, samples: 20, badIds: 0 },
  );
});

test('a client still connecting (no ping yet) is counted present but never flat', () => {
  const text = Array.from({ length: 10 }, () => '# userid name uniqueid connected ping loss state\n#  9 "New" STEAM_0:1:9 spawning').join('\n');
  assert.deepEqual(statusResult(statusRuns(text)), { mode: 'status', players: 1, judged: 1, flat: 0, samples: 10, badIds: 0 });
});

test('a ping of 0 is flat too (it used to be skipped)', () => {
  const text = Array.from({ length: 10 }, () => '# userid name uniqueid connected ping loss state\n#  9 "Zero" STEAM_0:1:9 1:00:00 0 0 active').join('\n');
  assert.equal(statusResult(statusRuns(text)).flat, 1);
});

test('duplicate SteamIDs and LAN / pending ids held all visit are bad ids', () => {
  const rows = [
    '#  2 "A" STEAM_0:1:7 1:00:00 50 0 active',
    '#  3 "B" STEAM_0:1:7 1:00:00 51 0 active',
    '#  4 "C" STEAM_0:1:7 1:00:00 52 0 active',
    '#  5 "D" STEAM_ID_LAN 1:00:00 53 0 active',
    '#  6 "E" STEAM_0:0:8 1:00:00 54 0 active',
  ];
  const text = Array.from({ length: 10 }, () => ['# userid name uniqueid connected ping loss state', ...rows].join('\n')).join('\n');
  const r = statusResult(statusRuns(text));
  assert.equal(r.players, 5, 'every connection counted, duplicates too');
  assert.equal(r.badIds, 3, 'two duplicates of STEAM_0:1:7 and one LAN id');
});

test('connected times: a batch that joined together mid-session, and a restart batch', () => {
  assert.equal(connectedSeconds('2:03:04'), 7384);
  assert.equal(connectedSeconds('45:10'), 2710);
  assert.equal(connectedSeconds('spawning'), null);
  // 10 real players who came and went over 6 h, then 12 who joined within a minute 2 h ago.
  const real = Array.from({ length: 10 }, (_, i) => 6 * 3600 - i * 1800 - 900);
  const batch = Array.from({ length: 12 }, (_, i) => 2 * 3600 + i * 5);
  const c = joinCluster([...real, ...batch]);
  assert.equal(c.timed, 22);
  assert.equal(c.joinCluster, 12);
  assert.ok(c.joinClusterAge > 3 * 3600, `began ${c.joinClusterAge} s after the oldest`);
  // Everyone back within a minute of a restart: the batch begins at the oldest join.
  const restart = joinCluster(Array.from({ length: 20 }, (_, i) => 3600 - i * 3));
  assert.equal(restart.joinCluster, 20);
  assert.equal(restart.joinClusterAge, 0);
});

test('status result carries the join batch from the fullest table', () => {
  const rows = (n) =>
    Array.from({ length: n }, (_, i) => `#  ${i + 2} "P${i}" STEAM_0:1:${100 + i} ${i < 8 ? '1:00:0' + (i % 10) : '5:00:00'} 60 0 active`);
  const text = Array.from({ length: 10 }, () => ['# userid name uniqueid connected ping loss state', ...rows(12)].join('\n')).join('\n');
  const r = statusResult(statusRuns(text));
  assert.equal(r.timed, 12);
  assert.equal(r.joinCluster, 8);
  assert.equal(r.joinClusterAge, 4 * 3600 - 7);
});

test('a2s fields: the count after leaving rides along only with the counts while in', () => {
  const samples = [{ players: 20, bots: 0 }, { players: 21, bots: 0 }, { players: 20, bots: 0 }];
  assert.deepEqual(a2sFields(samples, 40, 39), { a2sPlayers: 20, a2sBots: 0, joinBefore: 40, joinAfter: 20, a2sAfter: 39 });
  assert.deepEqual(a2sFields([], 40, 39), {});
});
