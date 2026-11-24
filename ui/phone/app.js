// Phone UI. Built from the mock (ui/phone/mock/app.js): same markup and
// rendering; the car's state comes from GET /state (every second) and the
// actions call the app's API. The music tab still shows the mock's data with
// its controls disabled (the player is not implemented yet).
// URL params: sim=1 (simulate the iPhone safe areas in a desktop browser)
"use strict";

const P = new URLSearchParams(location.search);
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
const esc = s => String(s ?? "").replace(/[&<>"']/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"}[c]));

// ---------------- music: mock data (player not implemented) ----------------
const library = [
    {artist: "Aoi Harbor", albums: [
        {name: "Coastline Drive", year: 2021, tracks: ["Morning Toll Gate", "Sea Breeze Junction", "Route 11", "Tunnel Lights", "Kawanoe", "Slow Curve", "Last Exit", "Homeward"]},
        {name: "Night Shift", year: 2023, tracks: ["Neon", "Overpass", "4 AM", "Parking Lot"]},
    ]},
    {artist: "Mikan Theory", albums: [
        {name: "Citrus", year: 2019, tracks: ["Yellow", "Peel", "Orchard", "Sour", "Sweet"]},
    ]},
    {artist: "The Karst Ensemble", albums: [
        {name: "Plateau", year: 2020, tracks: ["Himetsuru", "Limestone", "Windmill", "Cows", "Fog"]},
        {name: "Live at Tengu", year: 2022, tracks: ["Intro", "Plateau (Live)", "Encore"]},
        {name: "Sketches", year: 2024, tracks: ["One", "Two", "Three"]},
    ]},
    {artist: "古町ブラス", albums: [
        {name: "路面電車", year: 2018, tracks: ["大街道", "道後温泉", "坊っちゃん列車", "松山市駅"]},
    ]},
];
const durs = [222, 251, 198, 305, 187, 264, 240, 276];

// ---------------- state ----------------
// car state: replaced by every GET /state (see apply())
const S = {
    conn: true, // served by the car, so connected until a /state fails
    route: "none",       // none / searching / guiding / error
    dest: null,          // {name, addr, lat, lon, remain_m, dur_s, eta_sod, toll_m}
    hu: "auto", huEff: "hud",
    orient: "head",
    zoom: 0,
    cond: {toll: true, winding: false, wide: false},
    share: null,         // {name, addr, lat, lon, approx, age_s, dist_m}
    places: [],          // [{id, name, addr, lat, lon, dist_m}]
    // UI only
    editPlaces: false,
    confirm: null,       // {src: "share"} or {src: "place", id, ...place}, saved
    np: {ai: 0, bi: 0, ti: 2, pos: 83},
    playing: false,
    scope: "artist", shuffle: "off", repeat: "all", vol: 60,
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
    });
}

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
const tabOf = {places: "nav", confirm: "nav", artists: "music", artist: "music", album: "music"};
const zoomLabels = {"-2": "かなり広く", "-1": "広く", "0": "標準", "1": "詳しく", "2": "かなり詳しく"};
const scopes = ["album", "artist", "library"];
const huLabels = {hud: "HUD", nav: "ナビ", music: "音楽"};
const fmtTime = s => `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
const hue = str => [...str].reduce((h, c) => (h * 31 + c.charCodeAt(0)) >>> 0, 7) % 360;
const num = ([v, u]) => `${v}<small>${u}</small>`;
// meters -> [value, unit]: 850 m / 12.8 km / 154 km
const dist = m => m < 1000 ? [Math.round(m / 10) * 10, "m"] : m < 100000 ? [(m / 1000).toFixed(1), "km"] : [Math.round(m / 1000), "km"];
const distText = m => dist(m).join(" ");
const hmm = s => { const m = Math.round(s / 60); return `${Math.floor(m / 60)}:${String(m % 60).padStart(2, "0")}`; };
const clock = sod => { const m = Math.floor(sod / 60) % 1440; return `${Math.floor(m / 60)}:${String(m % 60).padStart(2, "0")}`; };
const ago = s => s < 60 ? "たった今" : s < 3600 ? `${Math.floor(s / 60)} 分前` : `${Math.floor(s / 3600)} 時間前`;
const llText = p => `${p.lat.toFixed(5)}, ${p.lon.toFixed(5)}`;

function paintCover(el, artist, album) {
    const h = hue(album);
    el.style.background = `linear-gradient(135deg, hsl(${h} 55% 42%), hsl(${(h + 50) % 360} 60% 18%))`;
    el.textContent = album[0];
}

// the place on the confirm screen, live (the share's age / distance update)
function confirmPlace() {
    const c = S.confirm;
    if (!c) return null;
    if (c.src === "share") return S.share && {...S.share, src: "share", saved: c.saved};
    return {...(S.places.find(p => p.id === c.id) || c), approx: false, src: "place"};
}

function view() {
    const a = library[S.np.ai], b = a.albums[S.np.bi];
    const la = library[S.lib.ai], lb = la.albums[S.lib.bi];
    const c = confirmPlace() || {};
    const d = S.dest;
    const has = d && d.remain_m !== undefined;
    return {
        huLabel: huLabels[S.huEff],
        huMode: S.hu === "auto" ? "自動で切り替え中" : "手動で固定中",
        route: d ? {
            name: esc(d.name), addr: esc(d.addr),
            remain: has ? num(dist(d.remain_m)) : "—",
            dur: has ? hmm(d.dur_s) : "—",
            eta: has ? clock(d.eta_sod) : "—",
            toll: has ? num(d.toll_m < 1000 ? [0, "km"] : dist(d.toll_m)) : "—",
        } : {},
        share: S.share ? {name: esc(S.share.name)} : {},
        zoomLabel: zoomLabels[S.zoom],
        editLabel: S.editPlaces ? "完了" : "編集",
        np: {title: b.tracks[S.np.ti], sub: `${a.artist} — ${b.name}`, pos: fmtTime(S.np.pos), len: fmtTime(durs[S.np.ti % durs.length])},
        lib: {artist: la.artist, album: lb.name, albumInfo: `${lb.year} · ${lb.tracks.length} 曲`},
        confirmBack: S.stack.length ? ({home: "ホーム", nav: "ナビ", places: "登録地点"}[S.stack.at(-1)] || "戻る") : "戻る",
        c: {
            name: esc(c.name), addr: esc(c.addr), approx: c.approx,
            src: c.src === "share" ? `Google マップから共有 · ${ago(c.age_s)}` : "登録地点",
            dist: c.dist_m !== undefined ? `直線 ${distText(c.dist_m)}` : "",
            ll: c.lat !== undefined ? llText(c) : "",
            goLabel: S.route !== "none" ? "目的地をここに変更" : "ここへ案内",
            canSave: c.src === "share" && !c.saved,
            isShare: c.src === "share",
        },
    };
}
const get = (o, path) => path.split(".").reduce((x, k) => (x == null ? x : x[k]), o);
// only touch the DOM when the content changed (a rebuilt button can swallow a tap)
const setHTML = (el, html) => { if (el._html !== html) { el._html = html; el.innerHTML = html; } };

// ---------------- render ----------------
function render() {
    const V = view();
    const root = document.documentElement;
    root.className = [
        P.get("sim") === "1" && "sim",
        !S.conn && "disc",
        `r-${S.route}`,
        S.share && "has-share",
        "no-music",
    ].filter(Boolean).join(" ");

    $$("[data-f]").forEach(el => setHTML(el, String(get(V, el.dataset.f) ?? "")));
    $$("[data-show]").forEach(el => { el.style.display = get(V, el.dataset.show) ? "" : "none"; });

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
    $$("[data-np-bar]").forEach(el => el.style.width = `${S.np.pos / durs[S.np.ti % durs.length] * 100}%`);
    $$("[data-vol]").forEach(el => { el.value = S.vol; el.style.setProperty("--p", `${S.vol}%`); });
    // thumbnail of the HU screen: not implemented yet
    $$("[data-hu-thumb]").forEach(el => setHTML(el,
        `<div style="display:grid;place-items:center;align-content:center;height:100%;font-size:12px;line-height:1.3;color:var(--off);text-align:center">${V.huLabel}<br><span style="font-size:10px">画像は未実装</span></div>`));
    const a = library[S.np.ai];
    $$('[data-cover="np"]').forEach(el => paintCover(el, a.artist, a.albums[S.np.bi].name));
    $$('[data-cover="lib"]').forEach(el => paintCover(el, library[S.lib.ai].artist, library[S.lib.ai].albums[S.lib.bi].name));
    $$("[data-condchips]").forEach(el => setHTML(el,
        [["toll", "有料道路"], ["winding", "ワインディング"], ["wide", "広い道"]]
            .map(([k, l]) => `<span class="chip ${S.cond[k] ? "on" : ""}">${l}${k === "toll" ? (S.cond[k] ? " 使う" : " 使わない") : ""}</span>`).join("")));

    renderPlaces();
    renderLibrary();
    renderMapPreview();

    // screens + tab bar
    $$(".screen").forEach(s => s.classList.toggle("on", s.id === `s-${S.screen}`));
    const curTab = tabOf[S.screen] === "nav" && S.screen === "confirm" && S.stack.at(-1) === "home" ? "home" : (tabOf[S.screen] || S.screen);
    setHTML($("#tabbar"), tabs.map(([id, l, ic]) =>
        `<button data-tab="${id}" class="${id === curTab ? "on" : ""}"><svg><use href="#${ic}"/></svg>${l}</button>`).join(""));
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
    setHTML($("[data-artists]"), library.map((a, i) =>
        `<button class="row" data-pick-artist="${i}"><div class="main"><div class="t">${a.artist}</div>
           <div class="s">${a.albums.length} アルバム</div></div><svg class="chev"><use href="#i-chev"/></svg></button>`).join(""));
    const la = library[S.lib.ai];
    const albums = $("[data-albums]");
    const before = albums._html;
    setHTML(albums, la.albums.map((b, i) =>
        `<button class="album" data-pick-album="${i}"><div class="cover" data-c="${i}"></div><div class="t">${b.name}</div><div class="s">${b.year} · ${b.tracks.length} 曲</div></button>`).join(""));
    if (albums._html !== before) $$("[data-albums] .cover").forEach(el => paintCover(el, la.artist, la.albums[+el.dataset.c].name));
    const lb = la.albums[S.lib.bi];
    const isCur = S.lib.ai === S.np.ai && S.lib.bi === S.np.bi;
    setHTML($("[data-tracks]"), lb.tracks.map((t, i) =>
        `<button class="row trk ${isCur && i === S.np.ti ? "cur" : ""}" data-pick-track="${i}"><span class="no">${String(i + 1).padStart(2, "0")}</span>
           <div class="main"><div class="t">${t}</div></div><span class="dur">${fmtTime(durs[i % durs.length])}</span></button>`).join(""));
}

function renderMapPreview() {
    // not implemented yet (will be a PNG drawn by the Pi): a plain placeholder
    setHTML($("[data-mapprev]"), `<rect width="343" height="180" fill="#080e1a"/>
      <rect x="6" y="6" width="331" height="168" rx="8" fill="none" stroke="#283446" stroke-width="1.5" stroke-dasharray="6 5"/>
      <g transform="translate(171 78)"><path d="M0 0 C-12 -16 -12 -30 0 -30 C12 -30 12 -16 0 0z" fill="#3cff6e" stroke="#032010" stroke-width="2"/><circle cy="-21" r="4" fill="#032010"/></g>
      <text x="171.5" y="112" text-anchor="middle" font-size="14" fill="#8296af">地図プレビューは未実装</text>`);
}

// ---------------- navigation & actions ----------------
function go(screen) {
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
    // music: disabled in the UI (no-music), kept from the mock
    "toggle-play": () => S.playing = !S.playing,
    next: () => { S.np.ti = (S.np.ti + 1) % library[S.np.ai].albums[S.np.bi].tracks.length; S.np.pos = 0; },
    prev: () => { if (S.np.pos > 3) S.np.pos = 0; else S.np.ti = Math.max(0, S.np.ti - 1); },
    stop: () => { S.playing = false; S.np.pos = 0; },
    "open-np-artist": () => { S.lib = {ai: S.np.ai, bi: S.np.bi}; go("artist"); },
    "play-album": () => { S.np = {ai: S.lib.ai, bi: S.lib.bi, ti: 0, pos: 0}; S.playing = true; },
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
    const t = e.target.closest("[data-go],[data-act],[data-tab],[data-toggle],[data-seg] button,[data-pick-place],[data-pick-artist],[data-pick-album],[data-pick-track]");
    if (!t) return;
    const d = t.dataset;
    if (d.tab) { S.stack = []; S.screen = d.tab; return render(); }
    if (d.go) {
        if (d.go === "confirm") S.confirm = {src: "share"};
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
    if (d.pickTrack) { S.np = {ai: S.lib.ai, bi: S.lib.bi, ti: +d.pickTrack, pos: 0}; S.playing = true; return render(); }
    const seg = t.parentElement.dataset.seg;
    if (seg) {
        S[seg] = t.dataset.v;
        if (seg === "hu" || seg === "orient") send("PUT", "/settings", {[seg]: t.dataset.v});
        // shuffle can't be wider than the play scope
        if (scopes.indexOf(S.shuffle) > scopes.indexOf(S.scope)) S.shuffle = S.scope;
        render();
    }
});
document.addEventListener("input", e => {
    if (e.target.matches("[data-zoom]")) {
        S.zoom = +e.target.value;
        send("PUT", "/settings", {zoom: S.zoom});
        render();
    }
    if (e.target.matches("[data-vol]")) { S.vol = +e.target.value; e.target.style.setProperty("--p", `${S.vol}%`); }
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
