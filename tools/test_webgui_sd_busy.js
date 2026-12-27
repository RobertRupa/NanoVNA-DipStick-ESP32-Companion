'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const runtimePath = path.join(__dirname, '..', 'main', 'webgui', 'views', 'runtime.js');
const runtimeSource = fs.readFileSync(runtimePath, 'utf8');
const busyStart = runtimeSource.indexOf('    function confirmSdBusyAction(');
const busyEnd = runtimeSource.indexOf('    function appendSdEntry(', busyStart);
assert.notEqual(busyStart, -1, 'SD busy dialog helper is present');
assert.ok(busyEnd > busyStart, 'SD busy wrapper follows its confirmation helper');
assert.match(runtimeSource, /withSdBusy\(uploadSdFile, 'Uploading file to NanoVNA-H4 SD card…'\)/,
  'SD uploads run with the visible busy dialog');
const busySource = runtimeSource.slice(busyStart, busyEnd);

function makeHarness(confirmResult = true) {
  const dialog = {
    open: false,
    showModal() { this.open = true; },
    close() { this.open = false; },
  };
  const message = {textContent: ''};
  let controlUpdates = 0;
  let notice = '';
  let confirmSawOpenDialog = null;
  const elements = {
    sdFilesBusyDialog: dialog,
    sdFilesBusyMessage: message,
    sdFilesStatus: {textContent: ''},
  };
  const harness = new Function(
    'window', 'byId', 'updateSdControls', 'notice',
    `let sdBusy = false; ${busySource}; return {withSdBusy, confirmSdBusyAction, isBusy: () => sdBusy};`,
  )(
    {
      confirm() {
        confirmSawOpenDialog = dialog.open;
        return confirmResult;
      },
    },
    id => elements[id],
    () => { controlUpdates++; },
    value => { notice = value; },
  );
  return {
    ...harness,
    dialog,
    message,
    elements,
    get notice() { return notice; },
    get controlUpdates() { return controlUpdates; },
    get confirmSawOpenDialog() { return confirmSawOpenDialog; },
  };
}

async function testBusyDialogTracksTransfer() {
  const harness = makeHarness();
  let finishTransfer;
  const transfer = new Promise(resolve => { finishTransfer = resolve; });
  const pending = harness.withSdBusy(() => transfer, 'Uploading file to NanoVNA-H4 SD card…');

  assert.equal(harness.dialog.open, true, 'the busy screen opens before the SD transfer starts');
  assert.equal(harness.message.textContent, 'Uploading file to NanoVNA-H4 SD card…');
  assert.equal(harness.isBusy(), true);
  finishTransfer();
  await pending;

  assert.equal(harness.dialog.open, false, 'the busy screen closes after the transfer completes');
  assert.equal(harness.isBusy(), false);
}

async function testBusyDialogClosesAfterFailure() {
  const harness = makeHarness();
  await harness.withSdBusy(async () => { throw new Error('SD transfer failed'); }, 'Uploading file…');
  assert.equal(harness.dialog.open, false, 'the busy screen closes after a failed transfer');
  assert.equal(harness.elements.sdFilesStatus.textContent, 'SD transfer failed');
  assert.equal(harness.notice, 'SD transfer failed');
}

async function testConfirmationTemporarilyClosesBusyDialog() {
  const accepted = makeHarness(true);
  await accepted.withSdBusy(async () => {
    assert.equal(accepted.confirmSdBusyAction('Replace existing file?'), true);
    assert.equal(accepted.confirmSawOpenDialog, false, 'confirmation is not hidden behind the busy screen');
    assert.equal(accepted.dialog.open, true, 'the busy screen resumes after confirmation');
  }, 'Uploading file…');
  assert.equal(accepted.dialog.open, false);

  const declined = makeHarness(false);
  await declined.withSdBusy(async () => {
    assert.equal(declined.confirmSdBusyAction('Replace existing file?'), false);
    assert.equal(declined.dialog.open, false, 'a declined confirmation does not reopen the busy screen');
  }, 'Uploading file…');
  assert.equal(declined.dialog.open, false);
}

(async () => {
  await testBusyDialogTracksTransfer();
  await testBusyDialogClosesAfterFailure();
  await testConfirmationTemporarilyClosesBusyDialog();
  process.stdout.write('WebGUI SD file busy-screen tests passed.\n');
})().catch(error => {
  process.stderr.write(`${error.stack || error}\n`);
  process.exitCode = 1;
});