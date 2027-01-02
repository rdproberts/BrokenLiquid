"use strict";
const el = id => document.getElementById(id);
const canvas = el("canvas");
const limit = 128 * 1024 * 1024;
const pointers = new Map();
let viewer, model = [], mode = 0, pickingPlane = false, flip = false, request = 0;
let noticeTimer, down, action, moved, ready;

function message(text = "", delay = 0) {
    clearTimeout(noticeTimer);
    el("message").textContent = text;
    el("message").hidden = !text;
    if (delay) noticeTimer = setTimeout(() => message(), delay);
}

function press(button, on) {
    button.setAttribute("aria-pressed", String(on));
}

function select(group, index) {
    Array.from(el(group).children).forEach((button, i) => press(button, index === i));
}

function reset() {
    viewer.pickMode(mode, false);
    el("result").textContent = "Pick one or two entities.";
}

function tool(id) {
    const measure = id === "measure" && el("ruler").hidden;
    const cut = id === "section" && el("sectioning").hidden;
    press(el("measure"), measure);
    press(el("section"), cut);
    el("ruler").hidden = !measure;
    el("sectioning").hidden = !cut;
    viewer.slice(false, 0, false);
    mode = measure ? 1 : 0;
    pickingPlane = false;
    reset();
    select("entities", 0);
    if (cut) plane(2);
}

function plane(index) {
    select("planes", index);
    pickingPlane = index === 3;
    mode = pickingPlane ? 1 : 0;
    reset();
    if (pickingPlane) {
        viewer.slice(false, 0, false);
        el("offset").disabled = true;
        el("distance").textContent = "Pick a flat face.";
    } else {
        range(index);
    }
}

function range(axis) {
    const slider = el("offset");
    const { min, max } = viewer.range(axis);
    slider.disabled = false;
    slider.min = Math.min(min, 0);
    slider.max = Math.max(max, 0);
    slider.value = axis < 0 ? 0 : (min + max) / 2;
    flip = axis < 0 && Math.abs(min) > Math.abs(max);
    updateSection();
}

function updateSection() {
    press(el("reverse"), flip);
    if (!el("offset").disabled) {
        el("distance").textContent = viewer.slice(true, Number(el("offset").value), flip);
    }
}

function icon(id) {
    const element = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    const use = document.createElementNS(element.namespaceURI, "use");
    use.setAttribute("href", "#" + id);
    element.append(use);
    return element;
}

function tree(items) {
    const list = document.createDocumentFragment();
    for (const [index, node] of items.entries()) {
        node.children = [];
        if (node.parent >= 0) items[node.parent].children.push(node);
        node.depth = node.parent < 0 ? 0 : items[node.parent].depth + 1;
        const button = document.createElement("button");
        button.style.setProperty("--depth", node.depth);
        const label = document.createElement("span");
        label.textContent = node.name || (node.body < 0 ? "Component" : "Body");
        button.title = label.textContent;
        button.append(icon(node.body < 0 ? "tree" : "box"), label, icon("eye"));
        node.button = button;
        const set = (target, show) => {
            target.visible = show;
            target.button.classList.toggle("off", !show);
            target.button.setAttribute("aria-label", (show ? "Hide " : "Show ") + target.button.title);
        };
        const branch = (target, show) => {
            set(target, show);
            target.children.forEach(child => branch(child, show));
        };
        set(node, true);
        button.onclick = () => {
            viewer.show(index, !node.visible, mode);
            branch(node, !node.visible);
            for (let i = node.parent; i >= 0; i = items[i].parent) {
                set(items[i], items[i].children.some(child => child.visible));
            }
            el("result").textContent = "Pick one or two entities.";
        };
        list.append(button);
    }
    el("nodes").replaceChildren(list);
    el("parts").hidden = innerWidth <= 830;
}

async function openModel(file) {
    const id = ++request;
    try {
        message("Opening model…");
        let data, name;
        if (typeof file === "string") {
            const url = new URL(file, location.href);
            if (url.origin !== location.origin || !/^https?:$/.test(url.protocol) ||
                !/\.(blview|glb)$/i.test(url.pathname) || url.username || url.password) {
                throw Error("Choose a .blview or .glb address on this site.");
            }
            name = decodeURIComponent(url.pathname.split("/").pop());
            const reply = await fetch(url, { mode: "same-origin", redirect: "error" });
            if (!reply.ok) throw Error("Cannot open this address. Choose a local file.");
            if (Number(reply.headers.get("Content-Length")) > limit) throw Error("File exceeds 128 MiB.");
            data = await reply.arrayBuffer();
        } else {
            name = file.name;
            if (file.size > limit) throw Error("File exceeds 128 MiB.");
            data = await file.arrayBuffer();
        }
        if (data.byteLength > limit) throw Error("File exceeds 128 MiB.");
        await ready;
        if (id !== request) return;
        const start = performance.now();
        model = viewer.open(new Uint8Array(data));
        // Mesh triangles support axis cuts but do not carry analytic faces or edges.
        const mesh = new DataView(data).getUint32(0, true) === 0x46546c67;
        el("measure").hidden = mesh;
        el("planes").lastElementChild.hidden = mesh;
        tree(model);
        el("filename").textContent = name;
        el("empty").hidden = true;
        el("tools").hidden = el("help").hidden = false;
        el("view").selectedIndex = 0;
        tool("");
        viewer.resize();
        viewer.fit();
        message();
        requestAnimationFrame(() => requestAnimationFrame(() => {
            console.info("First view", name, Math.round(performance.now() - start), "ms");
        }));
    } catch (error) {
        if (id === request) message(error.message || "Choose a .blview or BrokenLiquid .glb file.");
    }
}

function point(event) {
    const rect = canvas.getBoundingClientRect();
    return { x: (event.clientX - rect.left) * canvas.width / rect.width,
             y: (event.clientY - rect.top) * canvas.height / rect.height };
}

function pick(p) {
    if (!mode) return;
    try {
        const text = viewer.pick(p.x, p.y, pickingPlane);
        if (pickingPlane) {
            if (text) message(text, 2400);
            else {
                pickingPlane = false;
                mode = 0;
                viewer.pickMode(0, false);
                range(-1);
            }
        } else {
            el("result").textContent = text;
        }
    } catch {
        message(pickingPlane ? "Pick a flat face." : "Pick another entity.", 2400);
    }
}

canvas.onpointerdown = event => {
    if (!model.length || event.button > 1) return;
    event.preventDefault();
    canvas.setPointerCapture(event.pointerId);
    const p = point(event);
    pointers.set(event.pointerId, p);
    moved = pointers.size > 1;
    down = p;
    action = event.ctrlKey ? "pan" : event.shiftKey ? "zoom" : "turn";
    if (!moved && action === "turn") viewer.rotate(p.x, p.y, true);
};

canvas.onpointermove = event => {
    const p = point(event);
    const previous = pointers.get(event.pointerId);
    if (!previous) {
        if (mode && model.length) viewer.hover(p.x, p.y);
        return;
    }
    if (!moved && Math.hypot(p.x - down.x, p.y - down.y) < 4) return;
    moved = true;
    pointers.set(event.pointerId, p);
    const dx = p.x - previous.x, dy = p.y - previous.y;
    const other = Array.from(pointers.values()).find(q => q !== p);
    if (other) {
        const distance = q => Math.max(1, Math.hypot(q.x - other.x, q.y - other.y));
        viewer.pan(dx / 2, dy / 2);
        viewer.zoom(distance(p) / distance(previous));
    } else if (action === "pan") {
        viewer.pan(dx, dy);
    } else if (action === "zoom") {
        viewer.zoom(Math.exp(-dy / 180));
    } else {
        el("view").selectedIndex = 9;
        viewer.rotate(p.x, p.y, false);
    }
};

canvas.onlostpointercapture = event => pointers.delete(event.pointerId);
canvas.onpointercancel = event => pointers.delete(event.pointerId);
canvas.onpointerup = event => {
    if (!pointers.delete(event.pointerId)) return;
    if (!moved && event.button === 0) pick(point(event));
    if (pointers.size === 1) {
        const remaining = pointers.values().next().value;
        viewer.rotate(remaining.x, remaining.y, true);
    }
};
canvas.onwheel = event => {
    event.preventDefault();
    if (model.length) viewer.zoom(event.deltaY < 0 ? 1.15 : 1 / 1.15);
};
el("choose").onclick = el("browse").onclick = () => el("file").click();
el("file").onchange = event => {
    if (event.target.files.length) openModel(event.target.files[0]);
    event.target.value = "";
};
window.ondragover = event => {
    event.preventDefault();
    document.body.classList.add("dragging");
};
window.ondragleave = event => { if (!event.relatedTarget) document.body.classList.remove("dragging"); };
window.ondrop = event => {
    event.preventDefault();
    document.body.classList.remove("dragging");
    if (event.dataTransfer.files.length) openModel(event.dataTransfer.files[0]);
};
el("toggle").onclick = el("close").onclick = () => { el("parts").hidden = !el("parts").hidden; };
el("fit").onclick = () => viewer.fit();
el("view").onchange = event => {
    viewer.orient(event.target.selectedIndex);
    event.target.blur(); // keys go to the view again: F fits instead of picking "Front" from the list
};
el("measure").onclick = () => tool("measure");
el("section").onclick = () => tool("section");
el("reset").onclick = reset;
el("offset").oninput = updateSection;
el("reverse").onclick = () => { flip = !flip; updateSection(); };
Array.from(el("entities").children).forEach((button, i) => button.onclick = () => {
    mode = i + 1;
    select("entities", i);
    viewer.pickMode(mode, true);
});
Array.from(el("planes").children).forEach((button, i) => button.onclick = () => plane(i));
window.onkeydown = event => {
    if (!model.length) return;
    if (event.key === "Escape") tool("");
    if (event.key.toLowerCase() === "f" && !event.ctrlKey && !event.metaKey) viewer.fit();
};

ready = loadViewer({ canvas }).then(module => {
    viewer = new module.Viewer();
    viewer.start();
    new ResizeObserver(() => viewer.resize()).observe(canvas);
}).catch(error => {
    message("Cannot start WebGL. Check browser graphics settings and reload.");
    console.error(error);
    throw error;
});
const shared = new URL(location.href).searchParams.get("file");
if (shared) openModel(shared);
