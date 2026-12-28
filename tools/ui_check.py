import argparse
import asyncio
import base64
import json
import pathlib
import sys
import time
import urllib.request

import websockets

PORT = 9333


class Page:
    def __init__(self, ws, out):
        self.ws = ws
        self.out = out
        self.next_id = 0
        self.pending = {}
        self.errors = []
        self.results = []
        self.step_no = 0

    async def reader(self):
        async for raw in self.ws:
            msg = json.loads(raw)
            if "id" in msg and msg["id"] in self.pending:
                self.pending.pop(msg["id"]).set_result(msg)
            elif msg.get("method") == "Runtime.exceptionThrown":
                d = msg["params"]["exceptionDetails"]
                self.errors.append(f"exception: {d.get('exception', {}).get('description') or d.get('text')}")
            elif msg.get("method") == "Runtime.consoleAPICalled" and msg["params"]["type"] in ("error", "assert"):
                args = " ".join(str(a.get("value", a.get("description", ""))) for a in msg["params"]["args"])
                self.errors.append(f"console.error: {args}")
            elif msg.get("method") == "Log.entryAdded" and msg["params"]["entry"]["level"] == "error":
                e = msg["params"]["entry"]
                if "favicon" not in e.get("url", ""):
                    self.errors.append(f"log: {e['text']} {e.get('url', '')}")

    async def call(self, method, **params):
        self.next_id += 1
        future = asyncio.get_running_loop().create_future()
        self.pending[self.next_id] = future
        await self.ws.send(json.dumps({"id": self.next_id, "method": method, "params": params}))
        msg = await asyncio.wait_for(future, 300)
        if "error" in msg:
            raise RuntimeError(msg["error"])
        return msg["result"]

    async def js(self, expression):
        result = await self.call("Runtime.evaluate", expression=expression, returnByValue=True, awaitPromise=True)
        if "exceptionDetails" in result:
            d = result["exceptionDetails"]
            raise RuntimeError(d.get("exception", {}).get("description") or d.get("text"))
        return result["result"].get("value")

    async def shot(self, name):
        data = await self.call("Page.captureScreenshot", format="png")
        path = self.out / f"{self.step_no:02d}_{name}.png"
        path.write_bytes(base64.b64decode(data["data"]))
        return path

    async def step(self, name, expression, check=None, wait=0.8, screenshot=True):
        self.step_no += 1
        before = len(self.errors)
        started = time.time()
        try:
            value = await self.js(expression)
            await asyncio.sleep(wait)
            ok, detail = (check(value) if check else (True, ""))
        except Exception as exc:
            value, ok, detail = None, False, f"threw: {exc}"
        new_errors = self.errors[before:]
        if new_errors:
            ok = False
            detail = (detail + " | " if detail else "") + "; ".join(new_errors[:3])
        if screenshot:
            await self.shot(name)
        status = "PASS" if ok else "FAIL"
        line = f"[{status}] {self.step_no:02d} {name} ({time.time() - started:.1f}s) {detail}"
        print(line, flush=True)
        self.results.append((ok, line, value))
        return value


APP = "window.__mapToolApp"


def expect(predicate, describe):
    def check(value):
        try:
            return (bool(predicate(value)), describe(value))
        except Exception as exc:
            return (False, f"check failed: {exc} value={value!r}"[:300])
    return check


async def run(args):
    targets = json.load(urllib.request.urlopen(f"http://127.0.0.1:{PORT}/json"))
    target = next(t for t in targets if "maptool.xdi" in t.get("url", ""))
    out = pathlib.Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    async with websockets.connect(target["webSocketDebuggerUrl"], max_size=1 << 27) as ws:
        page = Page(ws, out)
        reader = asyncio.create_task(page.reader())
        await page.call("Runtime.enable")
        await page.call("Log.enable")
        await page.call("Page.enable")
        await page.call("Page.reload", ignoreCache=True)
        await asyncio.sleep(3)
        go = lambda pid: f"(location.hash = '#/{pid}', new Promise(r => setTimeout(r, 400)))"

        await page.step("home", f"{go('home')}.then(() => document.querySelector('.home h1')?.textContent)",
                        expect(lambda v: v and "CoD" in v, lambda v: f"title={v!r}"))
        await page.step("import_page", f"{go('import')}.then(() => {APP}.ctx.api('tool/state'))",
                        expect(lambda v: args.map in v["maps"], lambda v: f"pack={v['pack']} maps={v['maps']}"))
        await page.step("load_map", f"{APP}.ctx.loadMap('{args.map}').then(s => ({{ name: s.scene.name, stats: s.scene.stats, spawns: {APP}.store.project.spawns.length, nodes: {APP}.store.project.waypoints.nodes.length }}))",
                        expect(lambda v: v["stats"]["brushes"] > 100 and v["spawns"] > 0,
                               lambda v: f"brushes={v['stats']['brushes']} models={v['stats']['models']} spawns={v['spawns']} saved waypoints={v['nodes']}"), wait=4)
        await page.step("import_stats_rendered", "document.querySelectorAll('.page-dock:not([hidden]) .stats dd').length",
                        expect(lambda v: v >= 10, lambda v: f"{v} stat rows"))
        original_project = await page.js(f"JSON.stringify({APP}.store.project)")

        await page.step("models_page", f"{go('models')}.then(() => new Promise(r => setTimeout(r, 1500))).then(() => document.querySelectorAll('.page-dock:not([hidden]) .list.tall .list-item').length)",
                        expect(lambda v: v > 50, lambda v: f"{v} library rows"))
        await page.step("place_model", f"""(() => {{
            const page = {APP}.pages.find(p => p.id === 'models');
            page.selected = page.models.find(m => m.uses > 0).name;
            const before = {APP}.store.project.placed.length;
            page.placeAtView();
            return new Promise(r => setTimeout(() => r({{ before, after: {APP}.store.project.placed.length, sel: {APP}.store.selection, gizmo: !!{APP}.ctx.view.attached, model: page.selected }}), 2500));
        }})()""", expect(lambda v: v["after"] == v["before"] + 1 and v["sel"]["kind"] == "placed" and v["gizmo"],
                         lambda v: f"placed {v['model']}, gizmo attached={v['gizmo']}"), wait=1.5)
        await page.step("inspector_shows_placed", "document.querySelector('.inspector-title')?.textContent",
                        expect(lambda v: v and "Placed model" in v, lambda v: f"inspector={v!r}"))
        await page.step("undo_place", f"(() => {{ const n = {APP}.store.project.placed.length; {APP}.store.undo(); return [n, {APP}.store.project.placed.length]; }})()",
                        expect(lambda v: v[1] == v[0] - 1, lambda v: f"placed {v[0]} -> {v[1]}"))
        await page.step("redo_place", f"(() => {{ {APP}.store.redo(); return {APP}.store.project.placed.length; }})()",
                        expect(lambda v: v >= 1, lambda v: f"placed={v}"))

        await page.step("materials_page", f"{go('materials')}.then(() => new Promise(r => setTimeout(r, 2500))).then(() => ({{ rows: document.querySelectorAll('.material-row').length, thumbs: [...document.querySelectorAll('.thumb')].filter(t => t.style.backgroundImage).length }}))",
                        expect(lambda v: v["rows"] > 50 and v["thumbs"] > 20, lambda v: f"{v['rows']} materials, {v['thumbs']} thumbnails"), wait=1)
        await page.step("hide_material", f"""(() => {{
            const mesh = {APP}.ctx.view.groups.render.children.find(m => m.userData.material === 'caulk') || {APP}.ctx.view.groups.render.children[0];
            const name = mesh.userData.material;
            {APP}.store.change('test hide', p => {{ p.materials[name] = {{ hidden: true }}; }});
            const hidden = !mesh.visible;
            {APP}.store.undo();
            return {{ name, hidden, back: mesh.visible }};
        }})()""", expect(lambda v: v["hidden"] and v["back"], lambda v: f"{v['name']}: hid then restored"))

        await page.step("collision_page", f"{go('collision')}.then(() => new Promise(r => setTimeout(r, 4000))).then(() => ({{ overlay: {APP}.ctx.view.groups.collision.visible, meshes: {APP}.ctx.view.groups.collision.children.length, sources: document.querySelectorAll('.source-row').length }}))",
                        expect(lambda v: v["overlay"] and v["meshes"] > 0 and v["sources"] > 10, lambda v: f"overlay meshes={v['meshes']} sources={v['sources']}"), wait=1)
        await page.step("add_blocker", f"""(() => {{
            const id = {APP}.store.newId();
            const c = {APP}.ctx.playBox.getCenter(new {APP}.ctx.view.THREE.Vector3());
            {APP}.store.change('test blocker', p => p.blockers.push({{ id, flags: 3, p: [c.x, c.y + 1.5, c.z], size: [4, 3, 4], yaw: 30 }}));
            {APP}.store.select({{ kind: 'blocker', id }});
            {APP}.ctx.frame();
            return new Promise(r => setTimeout(() => r({{ id, gizmo: !!{APP}.ctx.view.attached }}), 2500));
        }})()""", expect(lambda v: v["gizmo"], lambda v: f"blocker #{v['id']} selected"), wait=1)
        await page.step("collision_override", f"""(() => {{
            {APP}.store.change('test override', p => {{ p.materials['caulk'] = {{ collision: 'none' }}; }});
            return new Promise(r => setTimeout(r, 2500)).then(() => fetch('/api/tool/scene/collision')).then(r => r.arrayBuffer()).then(b => {{
                const tris = new DataView(b).getUint32(52, true);
                {APP}.store.undo();
                return tris;
            }});
        }})()""", expect(lambda v: v > 1000, lambda v: f"collision with caulk disabled: {v} tris"), wait=1)

        await page.step("gameplay_page", f"{go('gameplay')}.then(() => ({{ pills: document.querySelectorAll('.team-pill').length, rows: document.querySelectorAll('.page-dock:not([hidden]) .list.tall .list-item').length }}))",
                        expect(lambda v: v["pills"] == 3 and v["rows"] > 0, lambda v: f"{v['rows']} spawn rows"))
        await page.step("mode_filter", f"(() => {{ {APP}.ctx.layer.setModeFilter(4); const shown = {APP}.ctx.view.groups.gameplay.children.filter(o => o.userData.selection?.kind === 'spawn' && o.visible).length; {APP}.ctx.layer.setModeFilter(0); const all = {APP}.ctx.view.groups.gameplay.children.filter(o => o.userData.selection?.kind === 'spawn' && o.visible).length; return [shown, all]; }})()",
                        expect(lambda v: v[0] < v[1], lambda v: f"DOM-only spawns {v[0]} of {v[1]}"))
        await page.step("add_objective_and_volume", f"""(() => {{
            const c = {APP}.ctx.playBox.getCenter(new {APP}.ctx.view.THREE.Vector3());
            const o = {APP}.store.newId(), v = {APP}.store.newId();
            {APP}.store.change('test objective', p => p.objectives.push({{ id: o, kind: 'dom_a', label: 'A', p: [c.x, c.y, c.z], radius: 4 }}));
            {APP}.store.change('test volume', p => p.volumes.push({{ id: v, kind: 'kill', p: [c.x, c.y - 30, c.z], size: [400, 10, 400], yaw: 0 }}));
            {APP}.store.select({{ kind: 'objective', id: o }});
            return {{ objectives: {APP}.store.project.objectives.length, volumes: {APP}.store.project.volumes.length }};
        }})()""", expect(lambda v: v["objectives"] >= 1 and v["volumes"] >= 1, lambda v: f"{v}"), wait=1.5)
        await page.step("inspector_edit_spawn", f"""(() => {{
            const s = {APP}.store.project.spawns[0];
            {APP}.store.select({{ kind: 'spawn', id: s.id }});
            const select = document.querySelector('.inspector select');
            select.value = '2';
            select.dispatchEvent(new Event('change'));
            const team = {APP}.store.project.spawns[0].team;
            {APP}.store.undo();
            return {{ team, restored: {APP}.store.project.spawns[0].team === s.team, title: document.querySelector('.inspector-title')?.textContent }};
        }})()""", expect(lambda v: v["team"] == 2 and v["restored"], lambda v: f"team -> {v['team']}, undo restored; {v['title']}"))
        await page.step("duplicate_delete_shortcuts", f"""(() => {{
            const n = {APP}.store.project.spawns.length;
            window.dispatchEvent(new KeyboardEvent('keydown', {{ code: 'KeyD', ctrlKey: true }}));
            const dup = {APP}.store.project.spawns.length;
            window.dispatchEvent(new KeyboardEvent('keydown', {{ code: 'Delete' }}));
            const del = {APP}.store.project.spawns.length;
            return [n, dup, del];
        }})()""", expect(lambda v: v[1] == v[0] + 1 and v[2] == v[0], lambda v: f"spawns {v[0]} -> dup {v[1]} -> delete {v[2]}"))
        await page.step("snap_to_ground", f"""(() => {{
            const s = {APP}.store.project.spawns[0];
            return fetch('/api/tool/snap', {{ method: 'POST', body: JSON.stringify({{ points: [[s.p[0], s.p[1] + 5, s.p[2]]] }}) }}).then(r => r.json()).then(j => ({{ from: s.p, to: j.points[0] }}));
        }})()""", expect(lambda v: v["to"] and abs(v["to"][1] - v["from"][1]) < 2.0, lambda v: f"spawn y {v['from'][1]:.2f} -> ground {v['to'][1]:.2f}" if v['to'] else "no ground"))

        await page.step("waypoints_generate", f"""{go('waypoints')}.then(() => {APP}.pages.find(p => p.id === 'waypoints').generate()).then(() => ({{
            nodes: {APP}.store.project.waypoints.nodes.length, links: {APP}.store.project.waypoints.links.length }}))""",
                        expect(lambda v: v["nodes"] > 500 and v["links"] > v["nodes"], lambda v: f"{v['nodes']} nodes, {v['links']} links"), wait=2)
        await page.step("waypoint_select", f"(() => {{ const n = {APP}.store.project.waypoints.nodes[10]; {APP}.store.select({{ kind: 'node', id: n.id }}); return {{ gizmo: !!{APP}.ctx.view.attached, title: document.querySelector('.inspector-title')?.textContent }}; }})()",
                        expect(lambda v: v["gizmo"] and "Waypoint" in v["title"], lambda v: f"{v}"))

        await page.step("lighting_preset", f"""{go('lighting')}.then(() => {{
            const page = {APP}.pages.find(p => p.id === 'lighting');
            page.apply({{ id: 'golden', label: 'Golden hour', l: {{ hour: 18.5, sunAzimuth: 280, sunElevation: 12, sunIntensity: 2.0, sunColor: [1, 0.72, 0.45], ambient: 0.8, fogDensity: 0.004, fogColor: [0.95, 0.75, 0.55], exposure: 1.1 }} }});
            return {{ preset: {APP}.store.project.lighting.preset, fog: !!{APP}.ctx.view.scene.fog }};
        }})""", expect(lambda v: v["preset"] == "golden" and v["fog"], lambda v: f"{v}"), wait=1.5)
        await page.step("time_of_day_moves_sun", f"""(() => {{
            const page = {APP}.pages.find(p => p.id === 'lighting');
            page.commit('hour', 9, 'test hour');
            const l = {APP}.store.project.lighting;
            return {{ hour: l.hour, az: l.sunAzimuth, el: l.sunElevation }};
        }})()""", expect(lambda v: 120 < v["az"] < 150 and v["el"] > 30, lambda v: f"09:00 -> azimuth {v['az']:.0f}, elevation {v['el']:.0f}"), wait=1)

        await page.step("validate", f"{go('validate')}.then(() => new Promise(r => setTimeout(r, 4000))).then(() => ({{ verdict: document.querySelector('.verdict')?.textContent, issues: [...document.querySelectorAll('.issue-text')].map(e => e.textContent) }}))",
                        expect(lambda v: v["verdict"] is not None, lambda v: f"{v['verdict']} | " + " / ".join(v["issues"])[:400]), wait=0.5)

        await page.step("build_package", f"{go('build')}.then(() => {APP}.pages.find(p => p.id === 'build').build()).then(() => new Promise(r => setTimeout(r, 500))).then(() => ({{ text: document.querySelector('.build-result')?.innerText }}))",
                        expect(lambda v: v["text"] and "package built" in v["text"].lower() and "✖" not in v["text"], lambda v: (v["text"] or "").replace("\n", " | ")[:400]), wait=1)
        await page.step("export_xdcol", f"fetch('/api/project', {{ method: 'POST', body: JSON.stringify({APP}.store.project) }}).then(() => fetch('/api/tool/export/xdcol', {{ method: 'POST', body: JSON.stringify({{ uid: 'BD27FEFF6017BB210004E526F70778BB' }}) }})).then(r => r.json())",
                        expect(lambda v: v.get("ok"), lambda v: f"{v}"), screenshot=False)

        await page.step("save_and_reload_project", f"""(async () => {{
            const before = JSON.stringify({APP}.store.project);
            await {APP}.store.save();
            await {APP}.store.load();
            const after = JSON.stringify({APP}.store.project);
            return {{ same: before === after, size: after.length, dirty: {APP}.store.dirty }};
        }})()""", expect(lambda v: v["same"] and not v["dirty"], lambda v: f"round trip identical={v['same']} ({v['size']} chars JSON)"), screenshot=False)

        await page.step("xdefiant_page", f"{go('xdefiant')}.then(() => new Promise(r => setTimeout(r, 3000))).then(() => fetch('/api/admin/world/maps')).then(r => r.json()).then(j => ({{ maps: j.maps.length, page: !!document.querySelector('.full-page:not([hidden]) .xd') }}))",
                        expect(lambda v: v["page"], lambda v: f"{v['maps']} XDefiant maps listed"), wait=1)
        await page.step("log_page", f"{go('log')}.then(() => document.querySelectorAll('.log div').length)",
                        expect(lambda v: v > 3, lambda v: f"{v} log lines"))
        await page.step("help_overlay", "(() => { window.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyH' })); return !document.getElementById('help').hidden; })()",
                        expect(lambda v: v, lambda v: f"help shown={v}"))
        await page.step("close_help", "(() => { window.dispatchEvent(new KeyboardEvent('keydown', { code: 'Escape' })); location.hash = '#/gameplay'; return document.getElementById('help').hidden; })()",
                        expect(lambda v: v, lambda v: "closed"), wait=1.5)

        restored = await page.js(f"""(async () => {{
            await fetch('/api/project', {{ method: 'POST', body: {json.dumps(original_project)} }});
            await fetch('/api/project/save', {{ method: 'POST', body: '{{}}' }});
            await {APP}.store.load();
            return JSON.stringify({APP}.store.project) === {json.dumps(original_project)};
        }})()""")
        print(f"user project restored and saved: {restored}")

        reader.cancel()
        failed = [r for r in page.results if not r[0]]
        print(f"\n{len(page.results) - len(failed)}/{len(page.results)} passed; screenshots in {out}")
        if page.errors:
            print("JS errors seen:")
            for e in page.errors:
                print("  ", e)
        return 0 if not failed else 1


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--map", default="mp_nuked")
    parser.add_argument("--out", default="ui_check_out")
    args = parser.parse_args()
    sys.exit(asyncio.run(run(args)))


if __name__ == "__main__":
    main()
