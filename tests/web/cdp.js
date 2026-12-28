/* Minimal CDP client over chromium's --remote-debugging-pipe (fd 3/4).
 * Zero dependencies: JSON messages, NUL-delimited, flat sessions. */
'use strict';
const { spawn } = require('child_process');
const fs = require('fs');

class Cdp {
  constructor(opts = {}) {
    this.nextId = 1;
    this.pending = new Map();          // id -> {resolve, reject, method}
    this.eventHandlers = new Map();    // method -> [fn]
    this.buf = Buffer.alloc(0);
    this.opts = opts;
  }

  launch(extraArgs = []) {
    const args = [
      '--remote-debugging-pipe',
      '--headless=new',
      `--user-data-dir=${this.opts.profile}`,
      '--no-first-run', '--no-default-browser-check',
      '--disable-features=TranslateUI',
      '--window-size=1360,960',
      '--enable-unsafe-swiftshader',
      ...extraArgs,
      'about:blank',
    ];
    this.chrome = spawn('chromium', args, {
      stdio: ['ignore', 'ignore',
              fs.openSync(this.opts.chromeLog || '/dev/null', 'w'),
              'pipe', 'pipe'],
    });
    this.writePipe = this.chrome.stdio[3];
    this.readPipe = this.chrome.stdio[4];
    this.readPipe.on('data', (d) => this._onData(d));
    this.exited = new Promise((res) => this.chrome.on('exit', res));
  }

  _onData(d) {
    this.buf = Buffer.concat([this.buf, d]);
    let idx;
    while ((idx = this.buf.indexOf(0)) >= 0) {
      const raw = this.buf.slice(0, idx).toString('utf8');
      this.buf = this.buf.slice(idx + 1);
      let msg;
      try { msg = JSON.parse(raw); } catch (e) { continue; }
      if (msg.id !== undefined && this.pending.has(msg.id)) {
        const p = this.pending.get(msg.id);
        this.pending.delete(msg.id);
        if (msg.error) p.reject(new Error(`${p.method}: ${msg.error.message}`));
        else p.resolve(msg.result);
      } else if (msg.method) {
        for (const fn of this.eventHandlers.get(msg.method) || []) fn(msg.params, msg.sessionId);
      }
    }
  }

  send(method, params = {}, sessionId) {
    const id = this.nextId++;
    const msg = { id, method, params };
    if (sessionId) msg.sessionId = sessionId;
    this.writePipe.write(JSON.stringify(msg) + '\0');
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject, method });
      setTimeout(() => {
        if (this.pending.has(id)) {
          this.pending.delete(id);
          reject(new Error(`CDP timeout: ${method}`));
        }
      }, this.opts.timeout || 60000);
    });
  }

  on(method, fn) {
    if (!this.eventHandlers.has(method)) this.eventHandlers.set(method, []);
    this.eventHandlers.get(method).push(fn);
  }

  async openPage(url) {
    const { targetId } = await this.send('Target.createTarget', { url: 'about:blank' });
    const { sessionId } = await this.send('Target.attachToTarget', { targetId, flatten: true });
    this.sessionId = sessionId;
    await this.send('Page.enable', {}, sessionId);
    await this.send('Runtime.enable', {}, sessionId);
    await this.send('DOM.enable', {}, sessionId);
    await this.navigate(url);
    return sessionId;
  }

  async navigate(url) {
    const loaded = new Promise((res) => {
      const h = () => res();
      this.on('Page.loadEventFired', h);
    });
    await this.send('Page.navigate', { url }, this.sessionId);
    await loaded;
  }

  /* Evaluate an expression; returns the JSON value. awaitPromise on. */
  async eval(expr) {
    const r = await this.send('Runtime.evaluate', {
      expression: expr, returnByValue: true, awaitPromise: true,
    }, this.sessionId);
    if (r.exceptionDetails) {
      throw new Error('page threw: ' +
        (r.exceptionDetails.exception?.description || r.exceptionDetails.text));
    }
    return r.result.value;
  }

  /* Fire-and-forget evaluate for calls that will block on a dialog. */
  evalDetached(expr) {
    return this.send('Runtime.evaluate', {
      expression: expr, returnByValue: true, awaitPromise: false,
    }, this.sessionId);
  }

  async waitFor(expr, ms = 30000, step = 250) {
    const end = Date.now() + ms;
    while (Date.now() < end) {
      let v = false;
      try { v = await this.eval(expr); } catch (e) { /* mid-nav */ }
      if (v) return v;
      await new Promise((r) => setTimeout(r, step));
    }
    throw new Error(`waitFor timed out: ${expr}`);
  }

  async setFileInput(selector, files) {
    const doc = await this.send('DOM.getDocument', {}, this.sessionId);
    const { nodeId } = await this.send('DOM.querySelector',
      { nodeId: doc.root.nodeId, selector }, this.sessionId);
    if (!nodeId) throw new Error(`no node for ${selector}`);
    await this.send('DOM.setFileInputFiles', { files, nodeId }, this.sessionId);
  }

  async screenshot(path) {
    const r = await this.send('Page.captureScreenshot', { format: 'png' }, this.sessionId);
    fs.writeFileSync(path, Buffer.from(r.data, 'base64'));
  }

  async key(key, code, vk) {
    for (const type of ['rawKeyDown', 'keyUp']) {
      await this.send('Input.dispatchKeyEvent', {
        type, key, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk,
      }, this.sessionId);
    }
  }

  async close() {
    try { await this.send('Browser.close'); } catch (e) { this.chrome.kill(); }
    await this.exited;
  }
}

/* Dialog choreography: every prompt/confirm/alert must be EXPECTED.
 * Unexpected dialogs are dismissed and recorded as failures. */
class DialogDirector {
  constructor(cdp) {
    this.cdp = cdp;
    this.transcript = [];
    this.native = [];         // browser dialogs: the page must open none
    cdp.on('Page.javascriptDialogOpening', (p, sessionId) => {
      this.native.push(`${p.type}: "${p.message}"`);
      cdp.send('Page.handleJavaScriptDialog', { accept: false }, sessionId);
    });
  }
  /* The page's own dialog (ctModal in web/shell.html), or null. */
  _state() {
    return this.cdp.eval(`(function(){
      var g=function(i){ return document.getElementById(i); };
      if (g('modal').style.display!=='flex') return null;
      var input=g('minput').style.display!=='none';
      return { type: input ? 'prompt' :
                 g('mcancel').style.display==='none' ? 'alert' : 'confirm',
               message: g('mbody').textContent, default: g('minput').value,
               error: g('merror').textContent, okDisabled: g('mok').disabled }; })()`);
  }
  async _wait(type, contains) {
    let ev = null;
    for (const end = Date.now() + 10000; Date.now() < end;) {
      ev = await this._state();
      if (ev && ev.type === type && ev.message.includes(contains)) return ev;
      await new Promise((r) => setTimeout(r, 50));
    }
    throw new Error(`wanted ${type} ~ "${contains}", got ` +
                    (ev ? `${ev.type}: "${ev.message}"` : 'no dialog in 10 s'));
  }
  _type(text) {
    return this.cdp.eval(`(function(){ var i=document.getElementById('minput');
      i.value=${JSON.stringify(text)}; i.dispatchEvent(new Event('input')); })()`);
  }
  _click(id) { return this.cdp.eval(`document.getElementById('${id}').click()`); }
  /* Expect a dialog of `type` whose body contains `contains`; answer it.
   * Returns the dialog as it opened. */
  async expect(type, contains, { accept = true, text } = {}) {
    const ev = await this._wait(type, contains);
    this.transcript.push({ ...ev, answered: { accept, text } });
    if (text !== undefined) await this._type(text);
    if (accept && (await this._state()).okDisabled)
      throw new Error(`"${text}" refused: ` + (await this._state()).error);
    await this._click(accept ? 'mok' : 'mcancel');
    return ev;
  }
  /* Type a name the dialog has to refuse: OK is off and the reason shows.
   * OK is pressed all the same, the dialog must stay; then cancel. */
  async expectRefused(contains, text, reason) {
    const ev = await this._wait('prompt', contains);
    this.transcript.push({ ...ev, answered: { accept: false, text } });
    await this._type(text);
    await this._click('mok');
    await this.cdp.eval(`document.getElementById('modalform')
      .dispatchEvent(new Event('submit', { cancelable: true }))`);
    const st = await this._state();
    const refused = !!st && st.okDisabled && st.error.includes(reason);
    if (st) await this._click('mcancel');
    return refused;
  }
  async assertQuiet() {
    const st = await this._state();
    if (st) throw new Error(`dialog left open: ${st.type}: "${st.message}"`);
    if (this.native.length)
      throw new Error('browser dialogs opened: ' + this.native.join('; '));
  }
}

module.exports = { Cdp, DialogDirector };
