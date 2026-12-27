const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const sourcePath = path.join(__dirname, '..', 'main', 'webgui', 'core', 'app_sidebar.js');
const context = {};
vm.runInNewContext(fs.readFileSync(sourcePath, 'utf8'), context, {filename: sourcePath});

function makeClassList() {
  const classes = new Set();
  return {
    add(name) { classes.add(name); },
    remove(name) { classes.delete(name); },
    toggle(name, force) {
      if (force) classes.add(name);
      else classes.delete(name);
      return force;
    },
    contains(name) { return classes.has(name); }
  };
}

function makeFixture() {
  const sidebar = {
    attributes: {},
    inert: false,
    setAttribute(name, value) { this.attributes[name] = value; }
  };
  const toggle = {
    attributes: {},
    listeners: new Map(),
    textContent: '',
    addEventListener(name, callback) { this.listeners.set(name, callback); },
    setAttribute(name, value) { this.attributes[name] = value; },
    click() { this.listeners.get('click')(); }
  };
  const documentRef = {body: {classList: makeClassList()}};
  const controller = context.createSdAppSidebar(sidebar, toggle, documentRef);
  return {controller, documentRef, sidebar, toggle};
}

function testSidebarStartsOpenAndCanBeHiddenAccessibly() {
  const {documentRef, sidebar, toggle} = makeFixture();
  assert.equal(documentRef.body.classList.contains('sd-app-sidebar-open'), true);
  assert.equal(sidebar.inert, false);
  assert.equal(sidebar.attributes['aria-hidden'], 'false');
  assert.equal(toggle.textContent, 'Hide apps');
  assert.equal(toggle.attributes['aria-expanded'], 'true');

  toggle.click();
  assert.equal(documentRef.body.classList.contains('sd-app-sidebar-open'), false);
  assert.equal(sidebar.inert, true);
  assert.equal(sidebar.attributes['aria-hidden'], 'true');
  assert.equal(toggle.textContent, 'Show apps');
  assert.equal(toggle.attributes['aria-expanded'], 'false');
  assert.equal(toggle.attributes['aria-label'], 'Show applications sidebar');
}

function testSidebarCanBeReopenedAndControlledProgrammatically() {
  const {controller, documentRef, sidebar, toggle} = makeFixture();
  toggle.click();
  controller.open();
  assert.equal(sidebar.inert, false);
  assert.equal(sidebar.attributes['aria-hidden'], 'false');
  controller.close();
  assert.equal(sidebar.inert, true);
  controller.toggle();
  assert.equal(documentRef.body.classList.contains('sd-app-sidebar-open'), true);
  assert.equal(toggle.attributes['aria-expanded'], 'true');
}

testSidebarStartsOpenAndCanBeHiddenAccessibly();
testSidebarCanBeReopenedAndControlledProgrammatically();
console.log('SD application sidebar tests passed.');