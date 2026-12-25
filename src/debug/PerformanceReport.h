#pragma once
#include "debug/PerformanceStages.h"
#include <algorithm>
#include <array>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <limits>
#include <string>

namespace Perf {
inline constexpr double missingPosition = std::numeric_limits<double>::lowest();
inline constexpr const char *modes[]{"Off", "Basic", "Detailed", "Trace"};
inline constexpr const char *scenes[]{"Load",    "Still",    "Flight", "Vista",
                                      "Village", "Circuits", "Edits",  "Endurance"};
inline constexpr const char *sizes[]{"Quick", "Standard", "Stress"};
inline int automatic = -1, preset = 0;
inline constexpr const char *columns[] = {"Frame ms",
                                          "Work ms",
                                          "Limiter ms",
                                          "Input ms",
                                          "Simulation ms",
                                          "Scene ms",
                                          "UI ms",
                                          "Present CPU ms",
                                          "GPU ms",
                                          "Injection ms",
                                          "Screen ms",
                                          "Composite ms",
                                          "RSS MiB",
                                          "VMA MiB",
                                          "Pending tasks",
                                          "Tick",
                                          "Waiting for terrain",
                                          "Draws",
                                          "Upload KiB",
                                          "Fence ms",
                                          "Prepare ms",
                                          "Record ms",
                                          "Submit ms",
                                          "Mode",
                                          "Elapsed ms",
                                          "Submission",
                                          "Queued updates",
                                          "Tick debt",
                                          "MSPT",
                                          "TPS",
                                          "Entities",
                                          "AI searches",
                                          "Path nodes",
                                          "X",
                                          "Z",
                                          "Streaming ms",
                                          "Entity ms",
                                          "Weather ms",
                                          "Block entities ms",
                                          "Redstone ms",
                                          "Reactions ms",
                                          "Fluid ms",
                                          "Random ticks ms",
                                          "Environment ms",
                                          "Active chunks",
                                          "Active blocks and light MiB",
                                          "LOD draws",
                                          "Scenario step"};
struct Sample {
    std::array<double, std::size(columns)> values{};
};
struct Report {
    std::deque<Sample> rows, trend;
    Tick start = now(), lost = 0, lastMemory = 0;
    uint64_t rss = 0, gpu = 0;
    void clear() {
        rows.clear();
        trend.clear();
        reset();
        start = now();
        lost = lastMemory = 0;
    }
    void add(Sample sample, bool benchmark) {
        // Keep a sparse trend across the entire run even if the raw window rolls over.
        if (benchmark && (trend.empty() || sample.values[24] - trend.back().values[24] >= 1000)) {
            if (trend.size() == 14400)
                trend.pop_front();
            trend.push_back(sample);
        }
        while (rows.size() >= (benchmark ? 120000u : 3600u)) {
            rows.pop_front();
            ++lost;
        }
        rows.push_back(sample);
    }
    void timing(uint64_t id, double frame, double injection, double screen, double composite) {
        if (!id)
            return;
        for (auto it = rows.rbegin(); it != rows.rend() && it - rows.rbegin() < 16; ++it) {
            auto &v = it->values;
            if (v[25] != double(id))
                continue;
            v[8] = frame;
            if (v[23] >= 2) {
                v[9] = injection;
                v[10] = screen;
                v[11] = composite;
            }
            if (!trend.empty() && trend.back().values[25] == double(id))
                trend.back() = *it;
            break;
        }
    }
    static std::ofstream file(const std::filesystem::path &path) {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(path);
        out.imbue(std::locale::classic());
        out << std::setprecision(15);
        return out;
    }
    // Also embed the metadata in a script element. Keep its closing tag out of device names.
    void save(const std::filesystem::path &dir, const std::string &label) const {
        std::filesystem::create_directories(dir);
        std::string safeLabel = label;
        for (char &c : safeLabel)
            if (c == '<' || static_cast<unsigned char>(c) < 32)
                c = ' ';
        auto json = file(dir / "run.json");
        auto html = file(dir / "index.html");
        html
            << R"HTML(<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1">
<title>MinecraftC | Performance</title>
<style>body{background:#101820;color:#edf5fb;font:15px system-ui;margin:4% auto;width:92%;max-width:1100px}
h1{letter-spacing:-1px}small,label,th{color:#7ed5cd}select,button,input{background:#203345;color:white;border:0;padding:10px;border-radius:6px}
section{padding:18px;background:#172533;margin:16px 0;border-radius:12px;overflow:auto}
canvas{width:100%;height:210px}td,th{padding:7px;text-align:right;white-space:nowrap}td:first-child,th:first-child{text-align:left}table{width:100%;font-variant-numeric:tabular-nums}p{line-height:1.6}</style>
<small>MINECRAFTC / PERFORMANCE</small><h1>Run comparison</h1>
<label>Add local run.json files in chronological order <input type=file multiple id=files accept=".json"></label>
<p id=info></p><section><select id=metric></select> <select id=view><option>Frames</option><option>Distribution</option><option>Run history · median</option><option>Whole run · 1 s samples</option></select>
<p id=range></p><canvas id=plot width=1000 height=210></canvas></section>
<section><p>Latest run · Δ median vs first run · durations ranked by P95 · missing samples excluded</p><table id=stats></table></section>
<script>const first=)HTML";
        for (auto *out : {&json, &html}) {
            auto &s = *out;
            s << "{\"schema\":1,\"label\":" << std::quoted(safeLabel) << ",\"lostFrames\":" << lost
              << ",\"lostEvents\":" << dropped.load() << ",\"columns\":[";
            bool comma = false;
            for (auto col : columns) {
                if (comma)
                    s << ',';
                comma = true;
                s << std::quoted(col);
            }
            s << "],\"rows\":[";
            const auto writeRows = [&](const auto &samples) {
                comma = false;
                for (const auto &row : samples) {
                    if (comma)
                        s << ',';
                    comma = true;
                    s << '[';
                    for (size_t i = 0; i < row.values.size(); ++i) {
                        if (i)
                            s << ',';
                        if ((row.values[i] < 0 && i != 33 && i != 34) || row.values[i] == missingPosition)
                            s << "null";
                        else
                            s << row.values[i];
                    }
                    s << ']';
                }
            };
            writeRows(rows);
            s << "],\"trend\":[";
            writeRows(trend);
            s << "]}";
        }
        json.close();
        html << R"HTML(;
const runs=[first],get=id=>document.getElementById(id),sel=get('metric'),view=get('view');
first.columns.forEach((c,i)=>sel.add(new Option(c,i)));
const values=(r,i)=>r.rows.map(x=>x[i]).filter(Number.isFinite),sort=a=>a.sort((x,y)=>x-y),
q=(a,p)=>a[Math.ceil(a.length*p)-1],med=(r,i)=>q(sort(values(r,i)),.5),fmt=x=>Number.isFinite(x)?x.toFixed(3):'—';
function refresh(){
const r=runs.at(-1),i=+sel.value,k=view.selectedIndex,c=get('plot').getContext('2d');
get('info').textContent=runs.map((a,n)=>'#'+(n+1)+' '+a.label+' · '+a.rows.length+' frames · dropped '+a.lostFrames+' frames / '+a.lostEvents+' events').join('  |  ');
let a=k===3?(r.trend||[]).map(x=>x[i]):k===2?runs.map(x=>med(x,i)):r.rows.map(x=>x[i]),max=a.reduce((m,x)=>Math.max(m,x||0),0);
let lo=a.reduce((m,x)=>Number.isFinite(x)?Math.min(m,x):m,Infinity);
const ft=values(r,0),total=ft.reduce((s,x)=>s+x,0);
get('range').textContent=fmt(lo)+' – '+fmt(max)+' '+first.columns[i]+'  ·  '+a.filter(Number.isFinite).length+' samples · '+fmt(total?1000*ft.length/total:NaN)+' FPS';
if(lo<0){a=a.map(x=>Number.isFinite(x)?x-lo:null);max-=lo}
if(k===1){let bins=Array(40).fill(0);for(let x of a)if(Number.isFinite(x))bins[Math.min(39,Math.floor(x*40/(max||1)))]++;a=bins;max=Math.max(...a)}
c.clearRect(0,0,1000,210);c.strokeStyle=c.fillStyle='#66d5c1';c.beginPath();
let connected=false;
a.forEach((x,j)=>{
 if(!Number.isFinite(x)){connected=false;return}
 let w=1000/a.length,h=200*x/(max||1);
 if(k===1||k===2)c.fillRect(j*w,205-h,w*.9,h);
 else if(connected)c.lineTo(j*w,205-h);
 else {c.moveTo(j*w,205-h);c.fillRect(j*w,205-h,1,1);connected=true}
});c.stroke();
let t=get('stats');t.replaceChildren();function row(list){let tr=t.insertRow();for(let x of list)tr.insertCell().textContent=x}
row(['Metric','N','Baseline','Median','P95','P99','Max','Δ','Δ %','Mean','Min']);
first.columns.map((name,j)=>{let v=sort(values(r,j)),m=q(v,.5),b=med(first,j),d=runs.length>1?m-b:NaN;
return [name,v.length,runs.length>1?b:NaN,m,q(v,.95),q(v,.99),v.at(-1),d,b?100*d/b:NaN,v.length?v.reduce((s,x)=>s+x,0)/v.length:NaN,v[0]]
}).sort((a,b)=>{
 const time=x=>x[0].endsWith(' ms')&&x[0]!=='Elapsed ms';
 if(time(a)!==time(b))return time(a)?-1:1;
 return time(a)?(b[4]||0)-(a[4]||0):0
}).forEach(x=>row([x[0],x[1],...x.slice(2).map(fmt)]))}
sel.onchange=view.onchange=refresh;get('files').onchange=async e=>{for(let f of e.target.files){try{let r=JSON.parse(await f.text());if(r.schema!==1||!Array.isArray(r.trend)||JSON.stringify(r.columns)!==JSON.stringify(first.columns)||!r.rows.concat(r.trend).every(a=>Array.isArray(a)&&a.length===first.columns.length&&a.every(x=>x===null||Number.isFinite(x))))throw Error();runs.push(r)}catch{alert('Invalid run: '+f.name)}}refresh()};refresh()</script>)HTML";
        html.close();
        std::vector<Event> copy;
        {
            std::lock_guard lock(guard);
            copy = events;
        }
        if (copy.empty())
            return;
        auto trace = file(dir / "trace.json");
        std::stable_sort(copy.begin(), copy.end(), [](auto a, auto b) {
            return a.start != b.start ? a.start < b.start : a.end > b.end;
        });
        trace << "{\"traceEvents\":[";
        bool comma = false;
        for (const auto &e : copy) {
            if (comma)
                trace << ',';
            comma = true;
            trace << "{\"pid\":1,\"tid\":" << e.tid << ",\"ts\":" << e.start / 1000.0
                  << ",\"name\":" << std::quoted(e.link ? "task" : e.name);
            if (e.link)
                trace << ",\"id\":" << e.link << ",\"ph\":\"" << (e.name[0] == 'e' ? 's' : 'f') << "\"";
            else
                trace << ",\"ph\":\"X\",\"dur\":" << (e.end - e.start) / 1000.0;
            trace << '}';
        }
        trace << "]}";
        trace.close();
    }
};
} // namespace Perf
