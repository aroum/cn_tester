import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { runInNewContext } from 'node:vm';

const html = readFileSync(process.env.TESTER_HTML || new URL('./index.html', import.meta.url), 'utf8');
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];
const { ReportReader, Tester, sendCommand, DfuAcks, dfuFrame, dfuWords, flashDfu, unpackFirmware, readFirmwareVersion, newDfuPort, PROTOCOL_VERSION, TARGET_IMAGE, TARGET_INIT, MASTER_IMAGE, MASTER_INIT } = runInNewContext(
  script + '\n({ ReportReader, Tester, sendCommand, DfuAcks, dfuFrame, dfuWords, flashDfu, unpackFirmware, readFirmwareVersion, newDfuPort, PROTOCOL_VERSION, TARGET_IMAGE, TARGET_INIT, MASTER_IMAGE, MASTER_INIT })',
  { TextEncoder, TextDecoder, setTimeout, clearTimeout, atob, Blob, Response, DecompressionStream }
);

function input(bytes, reportId = 0) {
  const buffer = new Uint8Array(66);
  buffer.set(bytes, 1);
  return { reportId, data: new DataView(buffer.buffer, 1, 64) };
}

test('parses firmware revision and protocol only for the expected board', () => {
  const revision = 'a'.repeat(40);
  const version = readFirmwareVersion('master', `Master: VERSION 1 ${revision}-dirty`);
  assert.equal(version.protocol, PROTOCOL_VERSION);
  assert.equal(version.commit, revision + '-dirty');
  assert.equal(readFirmwareVersion('target', `Master: VERSION 1 ${revision}`), null);
  assert.equal(readFirmwareVersion('target', 'Target: READY'), null);
  assert.equal(readFirmwareVersion('target', 'Target: VERSION 999 unknown').protocol, 999);
});

test('encodes a zero-padded output report with no report ID', async () => {
  let report;
  await sendCommand({
    sendReport(id, bytes) {
      assert.equal(id, 0);
      report = Buffer.from(bytes);
    }
  }, 'START_SEQUENCE');
  const expected = Buffer.alloc(64);
  expected.write('START_SEQUENCE');
  assert.deepEqual(report, expected);
  assert.throws(() => sendCommand({}, 'A'.repeat(64)), /report size/);
});

test('reassembles lines and UTF-8 across report boundaries', () => {
  const reader = new ReportReader();
  const line = 'x'.repeat(63) + '— P0_31, P1_13\r\n';
  const bytes = new TextEncoder().encode(line);
  assert.equal(reader.read(input(bytes.slice(0, 64), 1)).length, 0);
  assert.equal(reader.read(input(bytes.slice(0, 64))).length, 0);
  assert.equal(reader.read(input(bytes.slice(64)))[0], line.trim());
});

async function readyTester(t) {
  const commands = [];
  const tester = new Tester((...args) => commands.push(args), () => {});
  t.after(() => clearTimeout(tester.timeout));
  await tester.receive('master', 'Master: READY');
  await tester.receive('target', 'Target: READY');
  return {tester, commands};
}

const masterStage = (tester, stage, result) =>
  tester.receive('master', `Master: STAGE — ${stage}: ${result}`);

test('runs the full test, waits for Target levels and deduplicates pin requests', async t => {
  const {tester, commands} = await readyTester(t);
  await tester.receive('master', 'Master: BUTTON_PRESSED');
  assert.deepEqual(commands, [['master', 'START']]);

  for (const stage of ['ALL_HIGH', 'ALL_LOW']) {
    await masterStage(tester, stage, 'AWAIT');
    assert.deepEqual(commands.at(-1), ['target', 'START_' + stage]);
    await tester.receive('target', `Target: STAGE — ${stage}: OK`);
    assert.deepEqual(commands.at(-1), ['master', 'START_' + stage]);
    await masterStage(tester, stage, 'OK');
  }
  await masterStage(tester, 'SEQUENCE', 'AWAIT');
  assert.deepEqual(commands.slice(-2), [
    ['target', 'START_SEQUENCE'], ['master', 'START_SEQUENCE']
  ]);
  await masterStage(tester, 'SEQUENCE', 'AWAIT_PIN — P0_13(VCC)');
  assert.deepEqual(commands.at(-1), ['target', 'NEXT_PIN']);
  const count = commands.length;
  await masterStage(tester, 'SEQUENCE', 'AWAIT_PIN — P0_13(VCC)');
  assert.equal(commands.length, count);
  await tester.receive('target', 'Target: PIN_HIGH');
  assert.deepEqual(commands.at(-1), ['master', 'NEXT_PIN']);
  await tester.receive('master', 'Master: PIN_RESULT P0_13(VCC) | P0_13(VCC)');
  assert.equal(tester.pinResults[0].passed, true);
  assert.deepEqual(commands.at(-1), ['target', 'PIN_LOW']);
  await tester.receive('target', 'Target: PIN_LOW');
  assert.deepEqual(commands.at(-1), ['master', 'PIN_ADVANCE']);
  await masterStage(tester, 'SEQUENCE', 'AWAIT_PIN — P0_31');
  assert.deepEqual(commands.at(-1), ['target', 'NEXT_PIN']);
  await masterStage(tester, 'SEQUENCE', 'ALL OK');
  await masterStage(tester, 'SUCCESS', 'OK');
  assert.equal(tester.state, 'pass');
});

test('records opens and extra HIGH pins, then advances to the next pin', async t => {
  const {tester, commands} = await readyTester(t);
  await tester.start();
  for (const [expected, actual] of [['P0_31', 'none'], ['P0_29', 'P0_29, P0_02']]) {
    await masterStage(tester, 'SEQUENCE', 'AWAIT_PIN — ' + expected);
    await tester.receive('target', 'Target: PIN_HIGH');
    await tester.receive('master', `Master: PIN_RESULT ${expected} | ${actual}`);
    assert.deepEqual(commands.at(-1), ['target', 'PIN_LOW']);
    await tester.receive('target', 'Target: PIN_LOW');
    assert.deepEqual(commands.at(-1), ['master', 'PIN_ADVANCE']);
  }
  assert.deepEqual([...tester.pins], ['P0.31', 'P0.29', 'P0.02']);
  assert.equal(tester.pinResults.length, 2);
  assert(tester.pinResults.every(result => !result.passed));
  await masterStage(tester, 'SEQUENCE', 'FAILED');
  await tester.receive('master', 'Master: FAIL');
  assert.equal(tester.state, 'fail');
});

test('does not blame working pins for lines already high during All Low', async t => {
  const {tester} = await readyTester(t);
  await tester.start();
  await masterStage(tester, 'ALL_HIGH', 'ERROR. LOW_PINS: P0_29, P0_02, P0_20');
  const stuck = 'P1_15, P1_13, P1_00, P0_24, P0_22';
  await masterStage(tester, 'ALL_LOW', 'ERROR. HIGH_PINS: ' + stuck);

  for (const [expected, measured] of [
    ['P0_31', 'P0_31, ' + stuck],
    ['P0_29', stuck],
    ['P1_15', stuck],
    ['P0_09', 'P0_09, ' + stuck + ', P0_11']
  ]) {
    await masterStage(tester, 'SEQUENCE', 'AWAIT_PIN — ' + expected);
    await tester.receive('target', 'Target: PIN_HIGH');
    await tester.receive('master', `Master: PIN_RESULT ${expected} | ${measured}`);
    await tester.receive('target', 'Target: PIN_LOW');
  }
  assert.deepEqual(tester.pinResults.map(result => result.passed).join(','), 'true,false,false,false');
  assert.equal(tester.pins.has('P0.31'), false);
  assert.equal(tester.pins.has('P0.29'), true);
  assert.equal(tester.pins.has('P1.15'), true);
  assert.equal(tester.pins.has('P0.11'), true);
});

test('retains failed pins and stage results through completion', async t => {
  const {tester} = await readyTester(t);
  await tester.start();
  await masterStage(tester, 'ALL_HIGH', 'ERROR. LOW_PINS: P0_13(VCC), P1_13');
  await masterStage(tester, 'ALL_LOW', 'OK');
  await masterStage(tester, 'SEQUENCE', 'ALL OK');
  await tester.receive('master', 'Master: FAIL');
  assert.equal(tester.state, 'fail');
  assert.equal(tester.stages.ALL_HIGH, 'fail');
  assert.deepEqual([...tester.pins], ['P0.13', 'P1.13']);
  await tester.start();
  assert.equal(tester.pins.size, 0);
});

test('blocks a run without both devices and reports failed writes', async t => {
  const commands = [];
  const tester = new Tester((...args) => {
    commands.push(args);
    throw new Error('Master disconnected.');
  }, () => {});
  t.after(() => clearTimeout(tester.timeout));
  await tester.receive('master', 'Master: READY');
  await tester.start();
  assert.deepEqual(commands, []);
  await tester.receive('target', 'Target: READY');
  await tester.start();
  assert.equal(tester.state, 'fail');
  assert.equal(tester.status, 'Master disconnected.');
});

test('matches the adafruit-nrfutil HCI start packet and parses fragmented ACKs', () => {
  assert.equal(Buffer.from(dfuFrame(1, dfuWords(3, 4, 0, 0, 60064))).toString('hex'),
    'c0d14e01e003000000040000000000000000000000a0ea0000ed22c0');
  const reader = new DfuAcks();
  assert.equal(reader.read([0xc0, 0x10, 0, 0]).length, 0);
  assert.equal(reader.read([0xef, 0xc0]).length, 0);
  assert.equal(reader.read([0xc0, 0x10, 0, 0]).length, 0);
  assert.equal(reader.read([0xf0, 0xc0])[0], 2);
});

for (const [role, image, metadata] of [
  ['Target', TARGET_IMAGE, TARGET_INIT],
  ['Master', MASTER_IMAGE, MASTER_INIT]
]) {
  test(`streams the embedded ${role} image with init, data and final acknowledgement`, async () => {
    const [firmware, init] = await Promise.all([image, metadata].map(unpackFirmware));
    const announcement = Buffer.from(firmware).toString('latin1')
      .match(new RegExp(`${role}: VERSION [0-9]+ (?:[a-f0-9]{40}(?:-dirty)?|unknown)`));
    assert(announcement, 'Missing firmware version announcement');
    assert.equal(readFirmwareVersion(role.toLowerCase(), announcement[0]).protocol, PROTOCOL_VERSION);
    const payloads = [];
    let receive;
    let closed = false;
    let reading;
    const port = {
      getInfo: () => ({usbVendorId: 0x239a, usbProductId: 0x00b3}),
      async open(options) { assert.equal(options.baudRate, 115200); },
      async setSignals() {},
      async close() { closed = true; },
      readable: new ReadableStream({start(controller) { receive = controller; }, cancel() { reading = false; }}),
      writable: new WritableStream({write(frame) {
        reading = true;
        const packet = [];
        for (let i = 1; i < frame.length - 1; i++) {
          if (frame[i] === 0xdb) packet.push(frame[++i] === 0xdc ? 0xc0 : 0xdb);
          else packet.push(frame[i]);
        }
        payloads.push(Buffer.from(packet.slice(4, -2)));
        const ack = (((packet[0] & 7) + 1) % 8) << 3;
        receive.enqueue(Uint8Array.of(0xc0, ack, 0, 0));
        receive.enqueue(Uint8Array.of(-ack, 0xc0));
      }})
    };
    const progress = [];
    await flashDfu(port, firmware, init, percent => progress.push(percent), async () => {});
    assert.equal(payloads[0].readUInt32LE(0), 3);
    assert.equal(payloads[0].readUInt32LE(4), 4);
    assert.equal(payloads[0].readUInt32LE(16), firmware.length);
    assert.equal(payloads[1].readUInt32LE(0), 1);
    assert.deepEqual(payloads[1].subarray(4, -2), Buffer.from(init));
    assert.equal(payloads.at(-1).readUInt32LE(0), 5);
    const blocks = payloads.slice(2, -1);
    assert(blocks.every(block => block.readUInt32LE() === 4 && block.length <= 516));
    assert.deepEqual(Buffer.concat(blocks.map(block => block.subarray(4))), Buffer.from(firmware));
    assert.equal(progress.at(-1), 100);
    assert.equal(reading, false);
    assert.equal(closed, true);
  });
}

test('auto-selects only an unambiguous new authorized DFU port', () => {
  const port = (connected = true, usbProductId = 0x00b3) => ({
    connected, getInfo: () => ({usbVendorId: 0x239a, usbProductId})
  });
  const existing = port();
  const candidate = port();
  const baseline = new Set([existing]);
  assert.equal(newDfuPort([existing, port(false), port(true, 0x8029)], baseline), null);
  assert.equal(newDfuPort([existing, candidate], baseline), candidate);
  assert.equal(newDfuPort([existing, candidate, port()], baseline), null);
});

test('rejects a stalled DFU write instead of hanging', async () => {
  const firmware = await unpackFirmware(TARGET_IMAGE);
  const init = await unpackFirmware(TARGET_INIT);
  let closed = false;
  const port = {
    getInfo: () => ({usbVendorId: 0x239a, usbProductId: 0x00b3}),
    async open() {},
    async setSignals() {},
    async close() { closed = true; },
    readable: new ReadableStream({start() {}}),
    writable: new WritableStream({write() { return new Promise(() => {}); }})
  };
  await assert.rejects(
    flashDfu(port, firmware, init, () => {}, async () => {}, 25),
    /DFU write timed out/
  );
  assert.equal(closed, true);
});

test('rejects a different USB device or a corrupt image before opening the port', async () => {
  await assert.rejects(flashDfu({getInfo: () => ({usbVendorId: 0x239a, usbProductId: 0x8029})},
    new Uint8Array(4), new Uint8Array(14)), /Select the nice!nano DFU port/);
  await assert.rejects(flashDfu({getInfo: () => ({usbVendorId: 0x239a, usbProductId: 0x00b3})},
    new Uint8Array(4), new Uint8Array(14)), /CRC check/);
});
