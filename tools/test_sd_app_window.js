const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const sourcePath = path.join(__dirname, '..', 'main', 'webgui', 'core', 'app_window.js');
const context = {URL, URLSearchParams};
vm.runInNewContext(fs.readFileSync(sourcePath, 'utf8'), context, {filename: sourcePath});

function makeClassList() {
  const classes = new Set();
  return {
    add(name) { classes.add(name); },
    remove(name) { classes.delete(name); },
    contains(name) { return classes.has(name); }
  };
}

function makeFullscreenFixture(requestFullscreen) {
  const button = {
    textContent: '',
    attributes: {},
    setAttribute(name, value) { this.attributes[name] = value; }
  };
  const documentRef = {
    fullscreenElement: null,
    documentElement: {classList: makeClassList()},
    listeners: new Map(),
    addEventListener(name, callback) { this.listeners.set(name, callback); },
    async exitFullscreen() {
      this.fullscreenElement = null;
      this.listeners.get('fullscreenchange')();
    }
  };
  const runtime = {
    classList: makeClassList(),
    requestFullscreen: requestFullscreen === undefined ? undefined : requestFullscreen
  };
  if (requestFullscreen === 'native') {
    runtime.requestFullscreen = async function() {
      documentRef.fullscreenElement = this;
      documentRef.listeners.get('fullscreenchange')();
    };
  } else if (requestFullscreen === 'reject') {
    runtime.requestFullscreen = async () => { throw new Error('Fullscreen permission denied'); };
  }
  const controls = context.createSdAppWindowControls(runtime, button, documentRef);
  return {button, controls, documentRef, runtime};
}

async function testNativeFullscreenCanBeExited() {
  const {button, controls, documentRef, runtime} = makeFullscreenFixture('native');
  assert.equal(button.textContent, 'Full screen');
  await controls.toggle();
  assert.equal(documentRef.fullscreenElement, runtime);
  assert.equal(button.textContent, 'Exit full screen');
  assert.equal(button.attributes['aria-pressed'], 'true');
  documentRef.fullscreenElement = null;
  documentRef.listeners.get('fullscreenchange')();
  assert.equal(button.textContent, 'Full screen');
  assert.equal(button.attributes['aria-pressed'], 'false');
  await controls.toggle();
  assert.equal(documentRef.fullscreenElement, runtime);
  await controls.toggle();
  assert.equal(documentRef.fullscreenElement, null);
  assert.equal(button.textContent, 'Full screen');
  assert.equal(button.attributes['aria-pressed'], 'false');
}

async function testFallbackCanBeExitedAfterUnsupportedOrRejectedFullscreen() {
  for (const support of [undefined, 'reject']) {
    const {button, controls, documentRef, runtime} = makeFullscreenFixture(support);
    await controls.toggle();
    assert.equal(runtime.classList.contains('sd-app-fullscreen'), true);
    assert.equal(documentRef.documentElement.classList.contains('sd-app-window-fullscreen'), true);
    assert.equal(button.textContent, 'Exit full screen');
    await controls.exit();
    assert.equal(runtime.classList.contains('sd-app-fullscreen'), false);
    assert.equal(documentRef.documentElement.classList.contains('sd-app-window-fullscreen'), false);
    assert.equal(button.textContent, 'Full screen');
  }
}

function testNewTabUsesTheWebGUIHostAndClearsOpener() {
  let openedUrl;
  let openedTarget;
  const openedWindow = {};
  const windowRef = {
    location: {pathname: '/', origin: 'http://192.168.4.1'},
    open(url, target) {
      openedUrl = url;
      openedTarget = target;
      return openedWindow;
    }
  };
  assert.equal(context.openSdAppInNewTab('dipdesk', windowRef), true);
  const targetUrl = new URL(openedUrl);
  assert.equal(openedTarget, '_blank');
  assert.equal(targetUrl.pathname, '/');
  assert.equal(targetUrl.searchParams.get('app'), 'dipdesk');
  assert.equal(targetUrl.searchParams.has('token'), false);
  assert.equal(openedWindow.opener, null);

  assert.equal(context.openSdAppInNewTab('wiki', windowRef), true);
  assert.equal(new URL(openedUrl).searchParams.get('app'), 'wiki');

  windowRef.open = () => null;
  assert.equal(context.openSdAppInNewTab('wiki', windowRef), false);
  assert.equal(context.openSdAppInNewTab('', windowRef), false);
}

function testLaunchRequestCanBeReadAndRemovedWithoutOtherUrlState() {
  const locationRef = {
    search: '?tab=apps&app=wiki',
    href: 'http://192.168.4.1/?tab=apps&app=wiki#catalog'
  };
  let replacement;
  const historyRef = {replaceState(_state, _title, url) { replacement = url; }};
  assert.equal(context.requestedSdAppIdFromLocation(locationRef), 'wiki');
  context.clearSdAppLaunchRequest(locationRef, historyRef);
  assert.equal(replacement, '/?tab=apps#catalog');
}

(async () => {
  await testNativeFullscreenCanBeExited();
  await testFallbackCanBeExitedAfterUnsupportedOrRejectedFullscreen();
  testNewTabUsesTheWebGUIHostAndClearsOpener();
  testLaunchRequestCanBeReadAndRemovedWithoutOtherUrlState();
  console.log('SD application window controls and new-tab tests passed.');
})().catch(error => {
  console.error(error);
  process.exitCode = 1;
});