// Phone UI mock. All data is local; no API calls yet.
// URL params (for the gallery): screen=… route=none|searching|guiding|error conn=0 share=1
//   approx=0 hu=auto|hud|nav|music edit=1 src=share|place sim=1 playing=0
"use strict";

const P = new URLSearchParams(location.search);
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];

// ---------------- mock data ----------------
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

const S = {
    conn: P.get("conn") !== "0",
    route: P.get("route") || "guiding",
    hu: P.get("hu") || "auto",
    orient: "head",
    zoom: 0,
    cond: {toll: true, winding: false, wide: false},
    dest: {name: "石鎚スカイライン 土小屋", addr: "愛媛県上浮穴郡久万高原町", remain: [64.6, "km"], dur: "1:52", eta: "14:01", toll: [21.3, "km"]},
    share: P.get("share") === "1" ? {name: "道後温泉本館", addr: "愛媛県松山市道後湯之町5-6", approx: P.get("approx") !== "0", ll: "33.85212, 132.78638", dist: "3.2 km", age: "1 分前"} : null,
    places: [
        {name: "自宅", addr: "愛媛県松山市", dist: "0.4 km"},
        {name: "職場", addr: "愛媛県松山市三番町", dist: "2.1 km"},
        {name: "石鎚スカイライン 土小屋", addr: "愛媛県上浮穴郡久万高原町", dist: "38 km"},
        {name: "四国カルスト 姫鶴平", addr: "愛媛県上浮穴郡久万高原町", dist: "52 km"},
        {name: "しまなみ海道 来島海峡SA", addr: "愛媛県今治市", dist: "41 km"},
        {name: "高知城", addr: "高知県高知市丸ノ内1-2-1", dist: "96 km"},
    ],
    editPlaces: P.get("edit") === "1",
    confirm: null, // {name, addr, approx, ll, dist, src: "share"|"place", saved}
    playing: P.get("playing") !== "0",
    np: {ai: 0, bi: 0, ti: 2, pos: 83},
    scope: "artist",
    shuffle: "off",
    repeat: "all",
    vol: 60,
    lib: {ai: 0, bi: 0},
    stack: [],
    screen: null,
};
if (P.get("route") === "none") S.dest = null;
if (P.get("src") === "place") S.confirm = {...S.places[3], approx: false, ll: "33.48410, 132.98120", src: "place"};
else if (S.share) S.confirm = {...S.share, src: "share"};

// ---------------- helpers ----------------
const tabs = [["home", "ホーム", "i-home"], ["nav", "ナビ", "i-nav"], ["music", "音楽", "i-music"]];
const tabOf = {places: "nav", confirm: "nav", artists: "music", artist: "music", album: "music"};
const zoomLabels = {"-2": "かなり広く", "-1": "広く", "0": "標準", "1": "詳しく", "2": "かなり詳しく"};
const scopes = ["album", "artist", "library"];
const huLabels = {hud: "HUD", nav: "ナビ", music: "音楽"};
const fmtTime = s => `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
const hue = str => [...str].reduce((h, c) => (h * 31 + c.charCodeAt(0)) >>> 0, 7) % 360;
const num = ([v, u]) => `${v}<small>${u}</small>`;

function paintCover(el, artist, album) {
    const h = hue(album);
    el.style.background = `linear-gradient(135deg, hsl(${h} 55% 42%), hsl(${(h + 50) % 360} 60% 18%))`;
    el.textContent = album[0];
}

function view() {
    const huEff = S.hu === "auto" ? (S.route === "guiding" || S.route === "searching" ? "nav" : "hud") : S.hu;
    const a = library[S.np.ai], b = a.albums[S.np.bi];
    const la = library[S.lib.ai], lb = la.albums[S.lib.bi];
    const c = S.confirm || {};
    return {
        huLabel: huLabels[huEff],
        huMode: S.hu === "auto" ? "自動で切り替え中" : "手動で固定中",
        huEff,
        route: S.dest ? {...S.dest, remain: num(S.dest.remain), toll: num(S.dest.toll)} : {},
        share: S.share || {},
        zoomLabel: zoomLabels[S.zoom],
        editLabel: S.editPlaces ? "完了" : "編集",
        np: {title: b.tracks[S.np.ti], sub: `${a.artist} — ${b.name}`, pos: fmtTime(S.np.pos), len: fmtTime(durs[S.np.ti % durs.length])},
        lib: {artist: la.artist, album: lb.name, albumInfo: `${lb.year} · ${lb.tracks.length} 曲`},
        confirmBack: S.stack.length ? ({home: "ホーム", nav: "ナビ", places: "登録地点"}[S.stack.at(-1)] || "戻る") : "戻る",
        c: {
            ...c,
            src: c.src === "share" ? `Google マップから共有 · ${c.age}` : "登録地点",
            dist: `直線 ${c.dist}`,
            goLabel: S.dest && S.route !== "none" ? "目的地をここに変更" : "ここへ案内",
            canSave: c.src === "share" && !c.saved,
            isShare: c.src === "share",
        },
    };
}
const get = (o, path) => path.split(".").reduce((x, k) => (x == null ? x : x[k]), o);

// ---------------- render ----------------
function render() {
    const V = view();
    const root = document.documentElement;
    root.className = [
        P.get("sim") === "1" && "sim",
        !S.conn && "disc",
        `r-${S.route}`,
        S.share && "has-share",
    ].filter(Boolean).join(" ");

    $$("[data-f]").forEach(el => { const v = get(V, el.dataset.f); el.innerHTML = v ?? ""; });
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
    $$("[data-hu-thumb]").forEach(el => {
        el.style.backgroundImage = V.huEff === "nav" ? "url(img/hu-nav.png)" : "";
        el.textContent = "";
        if (V.huEff !== "nav") el.innerHTML = `<div style="display:grid;place-items:center;height:100%;font-size:12px;color:var(--off)">${V.huLabel}</div>`;
    });
    const a = library[S.np.ai];
    $$('[data-cover="np"]').forEach(el => paintCover(el, a.artist, a.albums[S.np.bi].name));
    $$('[data-cover="lib"]').forEach(el => paintCover(el, library[S.lib.ai].artist, library[S.lib.ai].albums[S.lib.bi].name));
    $$("[data-condchips]").forEach(el => {
        el.innerHTML = [["toll", "有料道路"], ["winding", "ワインディング"], ["wide", "広い道"]]
            .map(([k, l]) => `<span class="chip ${S.cond[k] ? "on" : ""}">${l}${k === "toll" ? (S.cond[k] ? " 使う" : " 使わない") : ""}</span>`).join("");
    });

    renderPlaces();
    renderLibrary();
    renderMapPreview();

    // screens + tab bar
    $$(".screen").forEach(s => s.classList.toggle("on", s.id === `s-${S.screen}`));
    const curTab = tabOf[S.screen] === "nav" && S.screen === "confirm" && S.stack.at(-1) === "home" ? "home" : (tabOf[S.screen] || S.screen);
    $("#tabbar").innerHTML = tabs.map(([id, l, ic]) =>
        `<button data-tab="${id}" class="${id === curTab ? "on" : ""}"><svg><use href="#${ic}"/></svg>${l}</button>`).join("");
}

function renderPlaces() {
    const el = $("[data-places]");
    el.innerHTML = S.places.map((p, i) => S.editPlaces
        ? `<div class="row"><button class="del" data-act="del-place" data-i="${i}" aria-label="削除"><i></i></button>
             <div class="main"><input class="name-input" value="${p.name}" data-rename="${i}"><div class="s" style="margin-top:3px">${p.addr}</div></div>
             <svg class="grip"><use href="#i-grip"/></svg></div>`
        : `<button class="row" data-pick-place="${i}"><div class="pl-ic"><svg><use href="#i-star"/></svg></div>
             <div class="main"><div class="t">${p.name}</div><div class="s">${p.addr}</div></div>
             <span class="val">${p.dist}</span><svg class="chev"><use href="#i-chev"/></svg></button>`).join("");
}

function renderLibrary() {
    $("[data-artists]").innerHTML = library.map((a, i) =>
        `<button class="row" data-pick-artist="${i}"><div class="main"><div class="t">${a.artist}</div>
           <div class="s">${a.albums.length} アルバム</div></div><svg class="chev"><use href="#i-chev"/></svg></button>`).join("");
    const la = library[S.lib.ai];
    $("[data-albums]").innerHTML = la.albums.map((b, i) =>
        `<button class="album" data-pick-album="${i}"><div class="cover" data-c="${i}"></div><div class="t">${b.name}</div><div class="s">${b.year} · ${b.tracks.length} 曲</div></button>`).join("");
    $$("[data-albums] .cover").forEach(el => paintCover(el, la.artist, la.albums[+el.dataset.c].name));
    const lb = la.albums[S.lib.bi];
    const isCur = S.lib.ai === S.np.ai && S.lib.bi === S.np.bi;
    $("[data-tracks]").innerHTML = lb.tracks.map((t, i) =>
        `<button class="row trk ${isCur && i === S.np.ti ? "cur" : ""}" data-pick-track="${i}"><span class="no">${String(i + 1).padStart(2, "0")}</span>
           <div class="main"><div class="t">${t}</div></div><span class="dur">${fmtTime(durs[i % durs.length])}</span></button>`).join("");
}

function renderMapPreview() {
    // placeholder: the real UI will show a PNG rendered by the Pi
    const el = $("[data-mapprev]");
    if (el.dataset.done) return;
    el.dataset.done = 1;
    let seed = 5;
    const rnd = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
    let d = "";
    for (let i = 0; i < 26; i++) {
        let x = rnd() * 343, y = rnd() * 180;
        d += `M${x.toFixed(0)} ${y.toFixed(0)}`;
        for (let k = 0; k < 3; k++) { x += (rnd() - .5) * 140; y += (rnd() - .5) * 90; d += `L${x.toFixed(0)} ${y.toFixed(0)}`; }
    }
    el.innerHTML = `<rect width="343" height="180" fill="#080e1a"/>
      <path d="M0 150 Q120 120 200 165 T343 140 V180 H0z" fill="#0c2340"/>
      <path d="${d}" stroke="#283446" stroke-width="2" fill="none"/>
      <path d="M-10 60 C80 70 140 110 343 95" stroke="#c8a040" stroke-width="3" fill="none"/>
      <path d="M120 -10 C130 60 175 70 190 190" stroke="#c8a040" stroke-width="3" fill="none"/>
      <g transform="translate(171 86)"><path d="M0 0 C-12 -16 -12 -30 0 -30 C12 -30 12 -16 0 0z" fill="#3cff6e" stroke="#032010" stroke-width="2"/><circle cy="-21" r="4" fill="#032010"/></g>`;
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

function startRoute(dest) {
    S.dest = dest;
    S.route = "searching";
    render();
    setTimeout(() => { S.route = "guiding"; render(); }, 1500);
}

const actions = {
    "toggle-play": () => S.playing = !S.playing,
    next: () => { S.np.ti = (S.np.ti + 1) % library[S.np.ai].albums[S.np.bi].tracks.length; S.np.pos = 0; },
    prev: () => { if (S.np.pos > 3) S.np.pos = 0; else S.np.ti = Math.max(0, S.np.ti - 1); },
    stop: () => { S.playing = false; S.np.pos = 0; },
    "open-np-artist": () => { S.lib = {ai: S.np.ai, bi: S.np.bi}; go("artist"); },
    "play-album": () => { S.np = {ai: S.lib.ai, bi: S.lib.bi, ti: 0, pos: 0}; S.playing = true; },
    reroute: () => startRoute(S.dest),
    retry: () => startRoute(S.dest),
    "cancel-route": () => {
        if (S.route === "guiding") return sheet("案内を中止しますか？", "案内を中止", () => { S.route = "none"; S.dest = null; render(); });
        S.route = "none"; S.dest = null;
    },
    "edit-places": () => S.editPlaces = !S.editPlaces,
    "del-place": el => S.places.splice(+el.dataset.i, 1),
    "save-place": () => { S.places.push({name: S.confirm.name, addr: S.confirm.addr, dist: S.confirm.dist}); S.confirm.saved = true; },
    discard: () => { S.share = null; go("back"); },
    go: () => {
        const c = S.confirm;
        if (c.src === "share") S.share = null;
        S.stack = [];
        S.screen = "nav";
        startRoute({name: c.name, addr: c.addr, remain: [12.8, "km"], dur: "0:24", eta: "12:58", toll: [0, "km"]});
    },
};

document.addEventListener("click", e => {
    const t = e.target.closest("[data-go],[data-act],[data-tab],[data-toggle],[data-seg] button,[data-pick-place],[data-pick-artist],[data-pick-album],[data-pick-track]");
    if (!t) return;
    const d = t.dataset;
    if (d.tab) { S.stack = []; S.screen = d.tab; return render(); }
    if (d.go) {
        if (d.go === "confirm") S.confirm = {...S.share, src: "share"};
        return go(d.go);
    }
    if (d.act) { actions[d.act](t); return render(); }
    if (d.toggle) {
        S.cond[d.toggle] = !S.cond[d.toggle];
        return render();
    }
    if (d.pickPlace) { const p = S.places[+d.pickPlace]; S.confirm = {...p, approx: false, ll: "33.48410, 132.98120", src: "place"}; return go("confirm"); }
    if (d.pickArtist) { S.lib = {ai: +d.pickArtist, bi: 0}; return go("artist"); }
    if (d.pickAlbum) { S.lib.bi = +d.pickAlbum; return go("album"); }
    if (d.pickTrack) { S.np = {ai: S.lib.ai, bi: S.lib.bi, ti: +d.pickTrack, pos: 0}; S.playing = true; return render(); }
    const seg = t.parentElement.dataset.seg;
    if (seg) {
        S[seg] = t.dataset.v;
        // shuffle can't be wider than the play scope
        if (scopes.indexOf(S.shuffle) > scopes.indexOf(S.scope)) S.shuffle = S.scope;
        render();
    }
});
document.addEventListener("input", e => {
    if (e.target.matches("[data-zoom]")) { S.zoom = +e.target.value; render(); }
    if (e.target.matches("[data-vol]")) { S.vol = +e.target.value; e.target.style.setProperty("--p", `${S.vol}%`); }
    if (e.target.matches("[data-rename]")) S.places[+e.target.dataset.rename].name = e.target.value;
});
setInterval(() => {
    if (!S.playing) return;
    const len = durs[S.np.ti % durs.length];
    if (++S.np.pos >= len) actions.next();
    $$("[data-f='np.pos']").forEach(el => el.textContent = fmtTime(S.np.pos));
    $$("[data-np-bar]").forEach(el => el.style.width = `${S.np.pos / len * 100}%`);
}, 1000);

// ---------------- init ----------------
$$("[data-inc]").forEach(el => el.replaceWith($(`#t-${el.dataset.inc}`).content.cloneNode(true)));
const first = P.get("screen") || "home";
if (tabOf[first]) S.stack = [tabOf[first] === "nav" && first === "confirm" ? "home" : tabOf[first]];
if (first === "album" || first === "artist") S.stack = ["music", "artists", "artist"].slice(0, first === "album" ? 3 : 2);
S.screen = first;
render();
