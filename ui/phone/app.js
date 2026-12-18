// Phone UI. Built from the mock (var/phone-mock/app.js): same markup and
// rendering; the car's state comes from GET /state (every second) and the
// actions call the app's API. The music library comes from GET /music/library
// (once), covers from /music/cover/<album>.
// URL params: sim=1 (simulate the iPhone safe areas in a desktop browser)
"use strict";

const P = new URLSearchParams(location.search);
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
const esc = s => String(s ?? "").replace(/[&<>"']/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"}[c]));

// ---------------- music library ----------------
// {artists: [{name, albums: [{id, name, year, cover, tracks: [{id, title, len}]}]}]}, null until fetched
let library = null;
const albumById = {}; // id -> [artist index, album index]
async function loadLibrary() {
    try {
        library = await api("GET", "/music/library");
        library.artists.forEach((a, ai) => a.albums.forEach((b, bi) => albumById[b.id] = [ai, bi]));
        render();
    } catch (e) {
        console.warn(e);
    }
}

// ---------------- state ----------------
// car state: replaced by every GET /state (see apply())
const S = {
    conn: true, // served by the car, so connected until a /state fails
    route: "none",       // none / positioning / searching / guiding / error
    dest: null,          // {name, addr, lat, lon, remain_m, dur_s, eta_sod, toll_m}
    hu: "auto", huEff: "hud",
    orient: "head",
    zoom: 0,
    cond: {toll: true, winding: false, wide: false},
    share: null,         // {name, addr, lat, lon, approx, age_s, left_s, dist_m}
    lastShare: null,     // the share shown last (the banner keeps its name while it goes away)
    places: [],          // [{id, name, addr, lat, lon, dist_m}]
    // UI only
    editPlaces: false,
    confirm: null,       // {src: "share"} or {src: "place", id, ...place}, saved
    music: null,         // GET /state's music: {loaded, playing, range, shuffle, repeat, level, track, next}
    playing: false,
    spec_hud: "off", spec_music: "off", // the background spectrum's style per HU screen
    scope: "album", shuffle: "off", repeat: "all", vol: 80, // the segments' values (UI names); vol: the music level against the nav sounds
    noise: {road: 0, engine: 0, boost: 0}, // the output's boost from speed / rpm (dB at 100 km/h, dB / 1000 rpm, dB now)
    bt: null,            // the Bluetooth keyboard: {can_pair, devices: [{addr, name, connected}], op, found: [{addr, kind, name}], target, result, name, reason}
    keys: null,          // the key control's keys: {codes: [K1, K2, K3] (evdev), learn: 1-3 / null}
    keyHit: [0, 0, 0],   // when each key was just assigned (Date.now(); shown green for a moment)
    lib: {ai: 0, bi: 0},
    stack: [],
    screen: null,
};

// ---------------- API ----------------
let gen = 0;          // bumped by every change; a /state fetched across a change is stale
let dragging = false; // places reorder in progress: don't rebuild the list

async function api(method, path, body) {
    const r = await fetch(path, {
        method,
        headers: body ? {"Content-Type": "application/json"} : {},
        body: body ? JSON.stringify(body) : undefined,
        signal: AbortSignal.timeout(4000),
    });
    if (!r.ok) throw new Error(`${method} ${path}: ${r.status}`);
    return r.json();
}

function apply(st) {
    Object.assign(S, {
        conn: true, route: st.route, dest: st.dest || null, hu: st.hu, huEff: st.hu_eff,
        orient: st.orient, zoom: st.zoom, cond: st.cond, share: st.share || null, places: st.places,
        noise: st.noise || S.noise, bt: st.bt || null,
        spec_hud: st.spectrum?.hud ?? S.spec_hud, spec_music: st.spectrum?.music ?? S.spec_music,
    });
    // a key just assigned (the wait ended with a new code)
    const k = st.keys, old = S.keys;
    if (k && old?.learn && !k.learn && k.codes[old.learn - 1] !== old.codes[old.learn - 1]) {
        S.keyHit[old.learn - 1] = Date.now();
        setTimeout(render, keyHitMs + 50);
    }
    S.keys = k || null;
    if (S.share) S.lastShare = S.share;
    // the share on the confirm screen went (expired, used by the key, discarded, replaced): keep it, say so
    const c = S.confirm;
    if (c?.src === "share" && !c.gone) {
        if (S.share && shareKey(S.share) === shareKey(c.snap)) c.snap = S.share;
        else c.gone = true;
    }
    const m = st.music;
    if (m) {
        Object.assign(S, {
            music: m, playing: m.playing, vol: m.level,
            scope: toUi[m.range], shuffle: toUi[m.shuffle] || "off", repeat: repeatUi[m.repeat],
        });
        if (m.track && !library) loadLibrary();
    }
}
// the segments' names <-> the API's
const toUi = {all: "library", album: "album", artist: "artist", off: "off"};
const repeatUi = {none: "off", one: "track", all: "all"};
const repeatApi = {off: "none", track: "one", all: "all"};
const toApi = {library: "all", off: "off", track: "one", album: "album", artist: "artist", all: "all"};

const shareKey = s => s && `${s.name}|${s.lat}|${s.lon}`;
const shareTime = 60; // s (docs/keyboard-control.md)

let polling = 0;
async function poll() {
    const g = gen;
    polling++;
    try {
        const st = await api("GET", "/state");
        if (g === gen) apply(st);
    } catch (e) {
        if (g === gen) S.conn = false;
    }
    polling--;
    render();
}

// a change: optimistic local update already done by the caller; send, then refresh
async function send(method, path, body) {
    gen++;
    try {
        await api(method, path, body);
    } catch (e) {
        console.warn(e);
    }
    gen++;
    await poll();
}

// ---------------- helpers ----------------
const tabs = [["home", "ホーム", "i-home"], ["nav", "ナビ", "i-nav"], ["music", "音楽", "i-music"]];
const tabOf = {places: "nav", confirm: "nav", artists: "music", artist: "music", album: "music", keys: "home"};
const zoomLabels = {"-2": "かなり広く", "-1": "広く", "0": "標準", "1": "詳しく", "2": "かなり詳しく"};
const scopes = ["album", "artist", "library"];
const huLabels = {hud: "HUD", nav: "ナビ", music: "音楽"};
const fmtTime = s => { s = Math.floor(s); return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`; };
const hue = str => [...str].reduce((h, c) => (h * 31 + c.charCodeAt(0)) >>> 0, 7) % 360;
const num = ([v, u]) => `${v}<small>${u}</small>`;
// meters -> [value, unit]: 850 m / 12.8 km / 154 km
const dist = m => m < 1000 ? [Math.round(m / 10) * 10, "m"] : m < 100000 ? [(m / 1000).toFixed(1), "km"] : [Math.round(m / 1000), "km"];
const distText = m => dist(m).join(" ");
const hmm = s => { const m = Math.round(s / 60); return `${Math.floor(m / 60)}:${String(m % 60).padStart(2, "0")}`; };
const clock = sod => { const m = Math.floor(sod / 60) % 1440; return `${Math.floor(m / 60)}:${String(m % 60).padStart(2, "0")}`; };
const ago = s => s < 60 ? "たった今" : s < 3600 ? `${Math.floor(s / 60)} 分前` : `${Math.floor(s / 3600)} 時間前`;
const llText = p => `${p.lat.toFixed(5)}, ${p.lon.toFixed(5)}`;

// album: {name, cover}; without cover.jpg a gradient with the first letter
function paintCover(el, album) {
    const key = album ? album.cover || album.name : "";
    if (el._cover === key) return;
    el._cover = key;
    if (album?.cover) {
        el.style.background = `#1a2336 url("${album.cover}") center/cover`;
        el.textContent = "";
    } else {
        const name = album?.name || "♪", h = hue(name);
        el.style.background = `linear-gradient(135deg, hsl(${h} 55% 42%), hsl(${(h + 50) % 360} 60% 18%))`;
        el.textContent = [...name][0];
    }
}
const npAlbum = () => {
    const t = S.music?.track, ab = t && library && albumById[t.album];
    return ab ? library.artists[ab[0]].albums[ab[1]] : t ? {name: t.album_name} : null;
};
const libArtist = () => library?.artists[S.lib.ai];
const libAlbum = () => libArtist()?.albums[S.lib.bi];

// the place on the confirm screen, live (the share's age / distance update)
function confirmPlace() {
    const c = S.confirm;
    if (!c) return null;
    if (c.src === "share") return c.snap && {...c.snap, src: "share", saved: c.saved, gone: c.gone};
    return {...(S.places.find(p => p.id === c.id) || c), approx: false, src: "place"};
}

// ---------------- key control ----------------
// evdev key codes (linux/input-event-codes.h) -> labels
const keyLabels = (() => {
    const m = {1: "Esc", 14: "BS", 15: "Tab", 28: "Enter", 29: "Ctrl", 42: "Shift", 54: "右Shift", 56: "Alt", 57: "Space", 58: "Caps",
        12: "-", 13: "=", 26: "[", 27: "]", 39: ";", 40: "'", 41: "`", 43: "\\", 51: ",", 52: ".", 53: "/",
        102: "Home", 103: "↑", 104: "PgUp", 105: "←", 106: "→", 107: "End", 108: "↓", 109: "PgDn", 110: "Ins", 111: "Del",
        113: "ミュート", 114: "音量−", 115: "音量＋", 116: "電源", 139: "メニュー", 158: "戻る", 159: "進む", 172: "ホーム",
        163: "次の曲", 164: "再生/停止", 165: "前の曲", 166: "停止", 200: "再生", 201: "一時停止", 212: "カメラ", 352: "OK", 353: "選択"};
    [..."1234567890"].forEach((c, i) => m[2 + i] = c);
    [["QWERTYUIOP", 16], ["ASDFGHJKL", 30], ["ZXCVBNM", 44]].forEach(([r, b]) => [...r].forEach((c, i) => m[b + i] = c));
    [59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 87, 88].forEach((c, i) => m[c] = `F${i + 1}`);
    return m;
})();
const keyLabel = c => keyLabels[c] || `#${c}`;
const keyHitMs = 2000;
const keyRoles = ["画面の切り替え", "拡大 / 音量＋", "縮小 / 音量−"]; // the whole table: the help tooltip (index.html)
const btKinds = {keyboard: "キーボード", input: "入力機器", other: "その他の機器"};

function btView() {
    const b = S.bt;
    if (!b) return {summary: ""};
    const scanning = b.op === "scan" || b.op === "pair";
    return {
        summary: b.devices.length
            ? b.devices.map(d => `<div><span class="kb-dot ${d.connected ? "on" : ""}"></span>${esc(d.name)}${d.connected ? "" : '<span class="none">（未接続）</span>'}</div>`).join("")
            : '<span class="none">キーボードが登録されていません</span>',
        scanning,
        canAdd: b.can_pair && !scanning,
        addLabel: b.devices.length ? "別のキーボードに変更" : "キーボードを登録",
    };
}

function renderKeys() {
    const b = S.bt, k = S.keys;
    $("[data-keys-help]").classList.toggle("on", !!S.keysHelp);
    if (b) {
        const removing = b.op === "remove";
        setHTML($("[data-bt-devs]"), b.devices.length
            ? b.devices.map(d => `<div class="row"><div class="pl-ic"><svg><use href="#i-kbd"/></svg></div>
                <div class="main"><div class="t">${esc(d.name)}</div>${removing ? '<div class="s">解除しています…</div>'
                    : d.connected ? '<div class="s on">接続中</div>' : '<div class="s">未接続</div>'}</div>
                ${b.can_pair && !removing ? `<button class="link danger" data-act="bt-remove" data-addr="${esc(d.addr)}" data-name="${esc(d.name)}">解除</button>` : ""}</div>`).join("")
            : `<div class="row"><div class="pl-ic"><svg style="color:var(--off)"><use href="#i-kbd"/></svg></div><div class="main"><div class="t" style="color:var(--sub)">登録されていません</div>
                ${b.can_pair ? "" : '<div class="s">この環境では Bluetooth を使えません</div>'}</div></div>`);
        const msg = $("[data-bt-msg]");
        const idle = b.op === "none";
        const [cls, text] = !idle || b.result === "none" ? ["", ""]
            : b.result === "paired" ? ["ok", `${esc(b.name)} とペアリングしました`]
            : ["ng", `<svg><use href="#i-warn"/></svg>${b.reason === "nobluetooth" ? "Bluetooth が使えません" : `${esc(b.name)} とペアリングできませんでした`}`];
        msg.className = `msgbox ${cls}`;
        setHTML(msg, text);
        $("[data-f-icon]").setAttribute("href", b.devices.length ? "#i-bt" : "#i-plus");
        const order = {keyboard: 0, input: 1, other: 2};
        const found = [...b.found].sort((x, y) => order[x.kind] - order[y.kind]);
        setHTML($("[data-bt-found]"), found.length ? found.map(f => {
            const busy = b.op === "pair" && b.target === f.name;
            return `<button class="row ${f.kind === "other" ? "dimmed" : ""}" data-pick-bt="${esc(f.addr)}" ${b.op === "pair" ? "disabled" : ""}>
                <div class="pl-ic"><svg><use href="#i-${f.kind === "other" ? "dev" : "kbd"}"/></svg></div>
                <div class="main"><div class="t">${esc(f.name)}</div><div class="s">${busy ? "ペアリングしています…" : btKinds[f.kind]}</div></div>
                ${busy ? '<div class="mini-spin"></div>' : ""}</button>`;
        }).join("") : '<div class="row"><div class="main"><div class="t" style="color:var(--sub)">探しています…</div></div></div>');
    }
    if (k) {
        const now = Date.now();
        setHTML($("[data-keys]"), keyRoles.map((t, i) => k.learn === i + 1
            ? `<button class="row learn" data-learn="${i + 1}"><div class="kno">K${i + 1}</div>
                 <div class="main"><div class="t">キーを押してください</div><div class="s">もう一度タップで中止</div></div><div class="keycap wait">待機中</div></button>`
            : `<button class="row" data-learn="${i + 1}"><div class="kno">K${i + 1}</div>
                 <div class="main"><div class="t">${t}</div></div>
                 <div class="keycap ${now - S.keyHit[i] < keyHitMs ? "hit" : ""}">${esc(keyLabel(k.codes[i]))}</div></button>`).join(""));
    }
}

function view() {
    const t = S.music?.track;
    const la = libArtist(), lb = libAlbum();
    const c = confirmPlace() || {};
    const d = S.dest;
    const has = d && d.remain_m !== undefined;
    return {
        huLabel: huLabels[S.huEff],
        bt: btView(),
        route: d ? {
            name: esc(d.name), addr: esc(d.addr),
            remain: has ? num(dist(d.remain_m)) : "—",
            dur: !has ? "—" : d.dur_s < 0 ? "計測中" : hmm(d.dur_s),
            eta: !has ? "—" : d.eta_sod < 0 ? "計測中" : clock(d.eta_sod),
            toll: has ? num(d.toll_m < 1000 ? [0, "km"] : dist(d.toll_m)) : "—",
        } : {},
        share: {name: esc(S.lastShare?.name ?? "")},
        zoomLabel: zoomLabels[S.zoom],
        editLabel: S.editPlaces ? "完了" : "編集",
        np: t ? {title: esc(t.title), sub: esc(`${t.artist} — ${t.album_name}`), pos: fmtTime(t.pos), len: fmtTime(t.len)}
              : {title: S.music?.loaded === false ? "読み込み中…" : "曲がありません", sub: "", pos: "0:00", len: "0:00"},
        lib: lb ? {artist: esc(la.name), album: esc(lb.name), albumInfo: `${lb.year ? lb.year + " · " : ""}${lb.tracks.length} 曲`} : {},
        confirmBack: S.stack.length ? ({home: "ホーム", nav: "ナビ", places: "登録地点"}[S.stack.at(-1)] || "戻る") : "戻る",
        c: {
            name: esc(c.name), addr: esc(c.addr), approx: c.approx,
            src: c.src === "share" ? `Google マップから共有 · ${ago(c.age_s)}` : "登録地点",
            dist: c.dist_m !== undefined ? `直線 ${distText(c.dist_m)}` : "",
            ll: c.lat !== undefined ? llText(c) : "",
            goLabel: S.route !== "none" ? "目的地をここに変更" : "ここへ案内",
            canSave: c.src === "share" && !c.saved,
            live: c.src === "share" && !c.gone,
            gone: c.gone,
        },
    };
}
const get = (o, path) => path.split(".").reduce((x, k) => (x == null ? x : x[k]), o);
// only touch the DOM when the content changed (a rebuilt button can swallow a tap)
const setHTML = (el, html) => { if (el._html !== html) { el._html = html; el.innerHTML = html; } };

// opened from the home-screen icon (iOS sets navigator.standalone; display-mode needs a manifest)
const STANDALONE = navigator.standalone === true || matchMedia("(display-mode: standalone)").matches;

// ---------------- render ----------------
function render() {
    const V = view();
    const root = document.documentElement;
    root.className = [
        P.get("sim") === "1" && "sim",
        STANDALONE && "standalone",
        !S.conn && "disc",
        `r-${S.route}`,
        S.share && "has-share",
        !S.music?.track && "no-music",
    ].filter(Boolean).join(" ");

    $$("[data-f]").forEach(el => setHTML(el, String(get(V, el.dataset.f) ?? "")));
    $$("[data-show]").forEach(el => { el.style.display = get(V, el.dataset.show) ? "" : "none"; });
    $$("[data-disable]").forEach(el => { el.disabled = !!get(V, el.dataset.disable); });
    const left = S.share ? Math.max(0, S.share.left_s) / shareTime : 0;
    // it only glides down: a new share's full bar is set at once
    $$("[data-left]").forEach(el => {
        el.style.transition = left > (el._left ?? 0) ? "none" : "";
        el.style.transform = `scaleX(${left})`;
        el._left = left;
    });

    $$("[data-seg]").forEach(seg => {
        const cur = S[seg.dataset.seg];
        $$("button", seg).forEach(b => {
            b.classList.toggle("on", b.dataset.v === cur);
            if (seg.dataset.seg === "shuffle") b.disabled = scopes.indexOf(b.dataset.v) > scopes.indexOf(S.scope);
        });
    });
    $$("[data-toggle]").forEach(el => $(".switch", el).classList.toggle("on", S.cond[el.dataset.toggle]));
    $$("[data-zoom]").forEach(el => { el.value = S.zoom; el.style.setProperty("--p", `${(S.zoom + 2) * 25}%`); });
    $$("[data-playicon]").forEach(u => u.setAttribute("href", S.playing ? "#i-pause" : "#i-play"));
    $$("[data-np-bar]").forEach(el => el.style.width = `${S.music?.track ? S.music.track.pos / Math.max(1, S.music.track.len) * 100 : 0}%`);
    $$("[data-vol]").forEach(el => { el.value = S.vol; el.style.setProperty("--p", `${S.vol}%`); });
    renderNoise();
    // auto: which screen the HU shows now
    $$("[data-hu-eff]").forEach(el => setHTML(el, S.hu === "auto" ? `自動 · <b>${V.huLabel}</b>` : ""));
    $$('[data-cover="np"]').forEach(el => paintCover(el, npAlbum()));
    $$('[data-cover="lib"]').forEach(el => paintCover(el, libAlbum()));
    $$("[data-condchips]").forEach(el => setHTML(el,
        [["toll", "有料道路"], ["winding", "ワインディング"], ["wide", "広い道"]]
            .map(([k, l]) => `<span class="chip ${S.cond[k] ? "on" : ""}">${l}${k === "toll" ? (S.cond[k] ? " 使う" : " 使わない") : ""}</span>`).join("")));

    renderPlaces();
    renderLibrary();
    renderKeys();

    // screens + tab bar
    $$(".screen").forEach(s => s.classList.toggle("on", s.id === `s-${S.screen}`));
    const curTab = tabOf[S.screen] === "nav" && S.screen === "confirm" && S.stack.at(-1) === "home" ? "home" : (tabOf[S.screen] || S.screen);
    setHTML($("#tabbar"), tabs.map(([id, l, ic]) =>
        `<button data-tab="${id}" class="${id === curTab ? "on" : ""}"><svg><use href="#${ic}"/></svg>${l}</button>`).join(""));
}

const noiseText = {road: v => `100 km/h で <b>+${v} dB</b>`, engine: v => `1000 rpm ごとに <b>+${v.toFixed(1)} dB</b>`};
function renderNoise() {
    $$("[data-nz]").forEach(el => { const v = S.noise[el.dataset.nz]; el.value = v; el.style.setProperty("--p", `${v / +el.max * 100}%`); });
    $$("[data-nz-v]").forEach(el => { const v = S.noise[el.dataset.nzV]; el.innerHTML = v === 0 ? "補正なし" : noiseText[el.dataset.nzV](v); });
    $$("[data-boost]").forEach(el => el.innerHTML = `いま <b>+${S.noise.boost.toFixed(1)} dB</b>`);
}

function renderPlaces() {
    if (dragging || document.activeElement?.matches("[data-rename]")) return;
    setHTML($("[data-places]"), S.places.map(p => S.editPlaces
        ? `<div class="row" data-id="${p.id}"><button class="del" data-act="del-place" data-id="${p.id}" aria-label="削除"><i></i></button>
             <div class="main"><input class="name-input" value="${esc(p.name)}" data-rename="${p.id}"><div class="s" style="margin-top:3px">${esc(p.addr)}</div></div>
             <svg class="grip"><use href="#i-grip"/></svg></div>`
        : `<button class="row" data-pick-place="${p.id}"><div class="pl-ic"><svg><use href="#i-star"/></svg></div>
             <div class="main"><div class="t">${esc(p.name)}</div><div class="s">${esc(p.addr)}</div></div>
             <span class="val">${distText(p.dist_m)}</span><svg class="chev"><use href="#i-chev"/></svg></button>`).join(""));
}

function renderLibrary() {
    if (!library) return;
    setHTML($("[data-artists]"), library.artists.map((a, i) =>
        `<button class="row" data-pick-artist="${i}"><div class="main"><div class="t">${esc(a.name)}</div>
           <div class="s">${a.albums.length} アルバム</div></div><svg class="chev"><use href="#i-chev"/></svg></button>`).join(""));
    const la = libArtist();
    const albums = $("[data-albums]");
    const before = albums._html;
    setHTML(albums, la.albums.map((b, i) =>
        `<button class="album" data-pick-album="${i}"><div class="cover" data-c="${i}"></div><div class="t">${esc(b.name)}</div><div class="s">${b.year ? b.year + " · " : ""}${b.tracks.length} 曲</div></button>`).join(""));
    if (albums._html !== before) $$("[data-albums] .cover").forEach(el => paintCover(el, la.albums[+el.dataset.c]));
    const cur = S.music?.track?.id;
    setHTML($("[data-tracks]"), libAlbum().tracks.map((t, i) =>
        `<button class="row trk ${t.id === cur ? "cur" : ""}" data-pick-track="${t.id}"><span class="no">${String(i + 1).padStart(2, "0")}</span>
           <div class="main"><div class="t">${esc(t.title)}</div></div><span class="dur">${fmtTime(t.len)}</span></button>`).join(""));
}

// ---------------- navigation & actions ----------------
function leaveKeys(to) {
    if (to !== "keys") S.keysHelp = false;
    if (S.screen === "keys" && to !== "keys" && S.keys?.learn) { S.keys.learn = null; send("DELETE", "/keys/learn"); }
}
function go(screen) {
    leaveKeys(screen);
    if (screen === "back") { S.screen = S.stack.pop() || "home"; return render(); }
    if (!tabOf[screen]) S.stack = [];
    else if (S.screen) S.stack.push(S.screen);
    S.screen = screen;
    render();
    $(`#s-${screen} .scroll`)?.scrollTo(0, 0);
}

function sheet(msg, ok, fn) {
    $("[data-sheet-msg]").textContent = msg;
    $("[data-sheet-ok]").textContent = ok;
    $("#sheet").classList.add("on");
    $("[data-sheet-ok]").onclick = () => { $("#sheet").classList.remove("on"); fn(); };
}
$("[data-sheet-cancel]").onclick = () => $("#sheet").classList.remove("on");

function cancelRoute() {
    S.route = "none";
    S.dest = null;
    send("DELETE", "/route");
}

const actions = {
    // music (disabled by no-music until a track is there)
    "toggle-play": () => { S.playing = !S.playing; send("POST", "/music/toggle"); },
    next: () => send("POST", "/music/next"),
    prev: () => send("POST", "/music/prev"),
    stop: () => { S.playing = false; send("POST", "/music/stop"); },
    "open-np-artist": () => {
        const ab = S.music?.track && albumById[S.music.track.album];
        if (!ab) return;
        S.lib = {ai: ab[0], bi: ab[1]};
        S.stack.push("music"); S.screen = "artists"; // back leads to the artist list
        go("artist");
    },
    "play-album": () => { const b = libAlbum(); if (b) send("POST", "/music/play", {track: b.tracks[0].id}); },
    // key control
    "bt-scan": () => { S.bt = {...S.bt, op: "scan", found: [], result: "none"}; send("POST", "/bt/scan"); },
    "bt-stop": () => { S.bt = {...S.bt, op: "none"}; send("DELETE", "/bt/scan"); },
    "bt-remove": el => sheet(`${el.dataset.name} の登録を解除します。もう一度使うには、ペアリングし直してください。`, "登録を解除",
        () => { send("DELETE", `/bt/devices/${el.dataset.addr}`); }),
    "keys-help": () => S.keysHelp = !S.keysHelp,
    "keys-reset": () => { if (S.keys) S.keys.codes = [44, 45, 46]; send("PUT", "/settings", {keys: [44, 45, 46]}); },
    // nav
    reroute: () => { S.route = "searching"; send("POST", "/route/reroute"); },
    retry: () => { S.route = "searching"; send("POST", "/route/reroute"); },
    "cancel-route": () => {
        if (S.route === "guiding") return sheet("案内を中止しますか？", "案内を中止", () => { cancelRoute(); render(); });
        cancelRoute();
    },
    "edit-places": () => S.editPlaces = !S.editPlaces,
    "del-place": el => {
        const id = +el.dataset.id;
        S.places = S.places.filter(p => p.id !== id);
        send("DELETE", `/places/${id}`);
    },
    "save-place": () => {
        const c = confirmPlace();
        if (!c) return;
        S.confirm.saved = true;
        send("POST", "/places", {name: c.name, addr: c.addr, lat: c.lat, lon: c.lon});
    },
    discard: () => { S.share = null; send("DELETE", "/share"); go("back"); },
    go: () => {
        const c = confirmPlace();
        if (!c) return;
        S.stack = [];
        S.screen = "nav";
        S.route = "searching";
        S.dest = {name: c.name, addr: c.addr};
        (async () => {
            await send("POST", "/dest", {lat: c.lat, lon: c.lon, name: c.name, addr: c.addr});
            if (c.src === "share") { S.share = null; await send("DELETE", "/share"); }
        })();
    },
};

document.addEventListener("click", e => {
    // an open help tooltip: a tap anywhere else only closes it
    if (S.keysHelp && !e.target.closest("[data-keys-help],[data-act=keys-help]")) { S.keysHelp = false; return render(); }
    const t = e.target.closest("[data-go],[data-act],[data-tab],[data-toggle],[data-seg] button,[data-pick-place],[data-pick-artist],[data-pick-album],[data-pick-track],[data-pick-bt],[data-learn]");
    if (!t) return;
    const d = t.dataset;
    if (d.tab) { leaveKeys(d.tab); S.stack = []; S.screen = d.tab; return render(); }
    if (d.go) {
        if (d.go === "confirm") S.confirm = {src: "share", snap: S.share};
        return go(d.go);
    }
    if (d.act) { actions[d.act](t); return render(); }
    if (d.toggle) {
        S.cond[d.toggle] = !S.cond[d.toggle];
        send("PUT", "/settings", {[d.toggle]: S.cond[d.toggle]});
        return render();
    }
    if (d.pickPlace) {
        const p = S.places.find(p => p.id === +d.pickPlace);
        if (p) { S.confirm = {...p, src: "place"}; go("confirm"); }
        return;
    }
    if (d.pickArtist) { S.lib = {ai: +d.pickArtist, bi: 0}; return go("artist"); }
    if (d.pickAlbum) { S.lib.bi = +d.pickAlbum; return go("album"); }
    if (d.pickBt) {
        const f = S.bt?.found.find(f => f.addr === d.pickBt);
        S.bt = {...S.bt, op: "pair", target: f?.name ?? ""};
        send("POST", "/bt/pair", {addr: d.pickBt});
        return render();
    }
    if (d.learn) {
        const k = +d.learn, on = S.keys?.learn === k;
        if (S.keys) S.keys.learn = on ? null : k;
        if (on) send("DELETE", "/keys/learn"); else send("POST", "/keys/learn", {k});
        return render();
    }
    if (d.pickTrack) { send("POST", "/music/play", {track: +d.pickTrack}); return render(); }
    const seg = t.parentElement.dataset.seg;
    if (seg) {
        S[seg] = t.dataset.v;
        if (seg === "hu" || seg === "orient") send("PUT", "/settings", {[seg]: t.dataset.v});
        if (seg === "spec_hud" || seg === "spec_music") send("PUT", "/settings", {spectrum: {[seg.slice(5)]: t.dataset.v}});
        // shuffle can't be wider than the play scope
        if (scopes.indexOf(S.shuffle) > scopes.indexOf(S.scope)) S.shuffle = S.scope;
        if (seg === "scope" || seg === "shuffle" || seg === "repeat")
            send("PUT", "/music", {range: toApi[S.scope], shuffle: toApi[S.shuffle], repeat: repeatApi[S.repeat]});
        render();
    }
});
document.addEventListener("input", e => {
    if (e.target.matches("[data-zoom]")) {
        S.zoom = +e.target.value;
        send("PUT", "/settings", {zoom: S.zoom});
        render();
    }
    if (e.target.matches("[data-vol]")) {
        gen++; // a /state fetched while dragging is stale
        S.vol = +e.target.value;
        e.target.style.setProperty("--p", `${S.vol}%`);
    }
    if (e.target.matches("[data-nz]")) {
        gen++;
        S.noise = {...S.noise, [e.target.dataset.nz]: +e.target.value};
        renderNoise();
    }
});
// music level, noise compensation: sent on release
document.addEventListener("change", e => {
    if (e.target.matches("[data-vol]")) send("PUT", "/music", {level: S.vol});
    if (e.target.matches("[data-nz]")) send("PUT", "/settings", {noise: {[e.target.dataset.nz]: S.noise[e.target.dataset.nz]}});
});
// rename: sent when the field is left (or Enter)
document.addEventListener("change", e => {
    if (!e.target.matches("[data-rename]")) return;
    const id = +e.target.dataset.rename, name = e.target.value.trim();
    const p = S.places.find(p => p.id === id);
    if (!p || !name || name === p.name) return;
    p.name = name;
    send("PUT", `/places/${id}`, {name});
});
document.addEventListener("keydown", e => { if (e.key === "Enter" && e.target.matches("[data-rename]")) e.target.blur(); });

// places: drag a row by its handle; the order is sent on release
document.addEventListener("pointerdown", e => {
    const grip = e.target.closest(".grip");
    if (!grip) return;
    e.preventDefault();
    const row = grip.closest(".row"), list = row.parentElement;
    dragging = true;
    row.classList.add("dragging");
    // on the document: moving the row in the DOM drops pointer capture
    const move = ev => {
        const rows = $$(".row", list).filter(r => r !== row);
        const after = rows.find(r => { const b = r.getBoundingClientRect(); return ev.clientY < b.top + b.height / 2; });
        if (after) { if (row.nextElementSibling !== after) list.insertBefore(row, after); }
        else if (list.lastElementChild !== row) list.appendChild(row);
    };
    const up = () => {
        document.removeEventListener("pointermove", move);
        document.removeEventListener("pointerup", up);
        document.removeEventListener("pointercancel", up);
        row.classList.remove("dragging");
        dragging = false;
        const ids = $$(".row", list).map(r => +r.dataset.id);
        if (ids.join() !== S.places.map(p => p.id).join()) {
            S.places = ids.map(id => S.places.find(p => p.id === id));
            list._html = null; // rebuilt from S at the next render
            send("PUT", "/places/order", {ids});
        }
    };
    document.addEventListener("pointermove", move);
    document.addEventListener("pointerup", up);
    document.addEventListener("pointercancel", up);
});

// ---------------- init ----------------
$$("[data-inc]").forEach(el => el.replaceWith($(`#t-${el.dataset.inc}`).content.cloneNode(true)));
S.screen = "home";
render();
poll();
setInterval(() => { if (!polling) poll(); }, 1000);
// Safari stops timers in the background: refresh at once when shown again
document.addEventListener("visibilitychange", () => { if (!document.hidden) poll(); });
