// node --test observer/supervisor
// An unanswered launch names the windows in the way (a Steam dialog), never answering them.
import test from 'node:test';
import assert from 'node:assert/strict';
import { cleanWindowNames, blockingFromOutput, launchFailedWhy } from './supervisor.mjs';

test("Steam's own window, blanks and repeats are left out", () => {
  assert.deepEqual(cleanWindowNames(['Steam', '', '  ', "Garry's Mod - EULA", "Garry's Mod - EULA", 'Friends List']), [
    "Garry's Mod - EULA",
    'Friends List',
  ]);
});

test('names are cut, control characters dropped, at most eight kept', () => {
  const many = Array.from({ length: 20 }, (_, i) => `w${i}`);
  assert.equal(cleanWindowNames(many).length, 8);
  assert.equal(cleanWindowNames(['x'.repeat(300)])[0].length, 80);
  assert.deepEqual(cleanWindowNames(['a\u0000b\nc']), ['a b c']);
  assert.deepEqual(cleanWindowNames('not a list'), []);
  assert.deepEqual(cleanWindowNames([1, null, { a: 1 }, 'ok']), ['ok']);
});

test("game-ctl's output: the last marker line is read, anything else ignored", () => {
  const out = [
    '{"msg":"game_start_failed"}',
    'MEOWY_BLOCKING_WINDOWS ["old"]',
    'MEOWY_BLOCKING_WINDOWS ["Steam","Install - Garry\'s Mod"]',
  ].join('\n');
  assert.deepEqual(blockingFromOutput(out), ["Install - Garry's Mod"]);
  assert.equal(blockingFromOutput('nothing here'), null);
  assert.equal(blockingFromOutput('MEOWY_BLOCKING_WINDOWS {not json'), null);
  assert.equal(blockingFromOutput(undefined), null);
});

test('the failure names the windows, and fits the 200 characters the backend keeps', () => {
  assert.match(launchFailedWhy(['Steam Subscriber Agreement']), /Steam dialog may need a person.*Steam Subscriber Agreement/);
  assert.match(launchFailedWhy([]), /Steam never launched it/);
  assert.match(launchFailedWhy(null), /Steam never launched it/);
  assert.ok(launchFailedWhy(['abc']).length < 200);
});
