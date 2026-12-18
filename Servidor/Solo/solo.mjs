// The modules have separate heaps. Drain at the tick boundary so client
// packet handlers can reply without recursively entering the server.
export async function startSolo(client) {
  const version = new URL(import.meta.url).search;
  const { default: createTMSrv } = await import("./tmsrv.mjs" + version);
  const server = await createTMSrv({
    locateFile: name => new URL(name + version, import.meta.url).href,
    setStatus: message => client.openwydServerStatus?.(message),
    onAbort: reason => client.onAbort?.(reason),
  });
  const input = client._wyd_solo_input();
  // STRUCT_MOB followed by the 16 additional skill shortcuts.
  const hero = server._solo_start();
  if (!hero) throw new Error("TMSrv failed to load the world");
  client.HEAPU8.set(server.HEAPU8.subarray(hero, hero + 1040 + 16), input);
  if (!client._wyd_solo_enter()) throw new Error("Invalid character record");

  const pending = [];
  const stats = { sent: 0, received: 0, ticks: 0, mobs: 0 };
  client.soloSend = packet => {
    if (pending.length >= 256) return 0;
    pending.push(packet);
    return 1;
  };
  let firstFrame = true;
  const pump = () => {
    if (firstFrame) {
      client._wyd_solo_camera(0.78, -0.7, 10);
      firstFrame = false;
    }
    for (const packet of pending.splice(0)) {
      server.HEAPU8.set(packet, server._solo_inbox());
      stats.lastOpcode = server._solo_send(packet.length);
      stats.sent++;
    }
    stats.ticks = server._solo_tick();
    stats.mobs = server._solo_count();
    stats.x = server._solo_x();
    stats.y = server._solo_y();
    const length = server._solo_size();
    if (!length) return;
    const base = server._solo_output();
    const bytes = server.HEAPU8.subarray(base, base + length);
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.length);
    for (let pos = 0; pos < length;) {
      const size = view.getUint16(pos, true);
      if (size < 12 || size > 8192 || pos + size > length) throw new Error("Invalid TMSrv frame");
      client.HEAPU8.set(bytes.subarray(pos, pos + size), input);
      client._wyd_solo_receive(size);
      stats.received++;
      pos += size;
    }
    server._solo_drain();
  };

  const menu = document.createElement("details");
  menu.className = "display-controls";
  menu.id = "solo-menu";
  menu.style.cssText = "right:100px;z-index:21";
  menu.innerHTML = `<summary>Solo · Viajar ▾</summary>
    <div class="display-settings" style="min-width:184px;max-height:70vh;overflow:auto">
      <small>TK Celestial · Nível 200</small>
      <small>I · Inventário &nbsp; C · Personagem</small>
      <div id="solo-routes" style="display:grid;gap:5px"></div>
      <small>Recarregue para reiniciar a sessão.</small>
    </div>`;
  ["Dungeon · Demon Lord", "Deserto · Lugefer", "Submundo · Frenzy", "Gelo · Titã Berserker", "Armia", "Noatum"].forEach((name, index) => {
    const button = document.createElement("button");
    button.textContent = name;
    button.onclick = () => {
      pending.length = 0; // discard movements from the previous zone
      server._solo_travel(index);
      menu.open = false;
      document.getElementById("canvas").focus();
    };
    menu.querySelector("#solo-routes").append(button);
  });
  for (const event of ["mousedown", "pointerdown", "mouseup", "click", "wheel"]) {
    menu.addEventListener(event, e => e.stopPropagation());
  }
  document.body.append(menu);
  document.title = "OpenWyd · Solo";
  client.soloStats = stats;
  return { pump };
}
