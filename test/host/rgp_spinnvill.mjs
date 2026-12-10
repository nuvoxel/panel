// Spinnvill's own remote gamepad receiver (electron/main/remote-gamepad/receiver.ts),
// imported read-only from a Spinnvill checkout, listening for rgp_udp. Node >= 22.6
// with --experimental-strip-types. Prints what Spinnvill made of the panel's datagrams.
const [, , spinnvill, port, keyHex, panelId] = process.argv
const { RemoteGamepadReceiver } = await import(`${spinnvill}/electron/main/remote-gamepad/receiver.ts`)
const inputs = []
const logs = []
const r = new RemoteGamepadReceiver({
  input: (i) => inputs.push({ at: Date.now(), ...i }),
  changed: () => {},
  log: (m) => logs.push(m),
})
await r.listen("127.0.0.1", Number(port))
r.pair({ panelId, key: Buffer.from(keyHex, "hex") })
setTimeout(() => r.setArmed(true), 1200)
setTimeout(() => {
  const link = r.link()
  r.close()
  const live = inputs.filter((i) => i.live && i.pad.connected)
  const lb = live.filter((i) => i.pad.buttons === 16 && i.pad.axes[0] === 0.75)
  const released = inputs.filter((i) => !i.pad.connected)
  const t = live.map((i) => i.at)
  let maxGap = 0
  for (let k = 1; k < t.length; k++) maxGap = Math.max(maxGap, t[k] - t[k - 1])
  console.log(JSON.stringify({ inputs: inputs.length, live: live.length, lbHeld: lb.length,
    released: released.length, maxGapMsWhileLive: maxGap, link }, null, 1))
  console.log(logs.join("\n"))
  const ok = live.length > 50 && lb.length > 20 && released.length > 0 &&
    link.rejected === 0 && logs.some((l) => l.includes("bye"))
  console.log(ok ? "spinnvill interop: ok" : "spinnvill interop: FAILED")
  process.exit(ok ? 0 : 1)
}, 4500)
