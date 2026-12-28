//! Finds the target player's best ground dash chains in a set of replays and
//! exports them as TitanTrainer clips (drill format v2, kind "titan").
use boxcars::{ParserBuilder, Quaternion};
use serde::Serialize;
use std::path::{Path, PathBuf};
use titan_extractor::{euler, read_player, Frame};

const FPS: f32 = 60.0;
/// Longest pause between two dodges of the same chain. Titan's median gap is about 0.15 s.
const MAX_GAP: f32 = 0.35;
const LEAD: f32 = 0.35;
const TAIL: f32 = 0.35;
const MAX_CHAIN_SEC: f32 = 3.5;

#[derive(Serialize)]
struct Step {
    time: f32,
    label: String,
    hint: String,
    action: &'static str,
    dir: &'static str,
}

#[derive(Serialize)]
struct Drill {
    schema_version: u32,
    id: String,
    name: String,
    kind: &'static str,
    summary: String,
    source_replay: String,
    goal_speed: f32,
    steps: Vec<Step>,
    frames: Vec<[f32; 17]>,
}

/// A physics keyframe. Frames without a fresh state repeat the previous pose and are dropped.
#[derive(Clone)]
struct Key {
    t: f32,
    p: [f32; 3],
    v: [f32; 3],
    q: [f32; 4],
    throttle: f32,
    steer: f32,
    slide: bool,
    boosting: bool,
}

#[derive(Clone)]
struct Chain {
    source: String,
    start: f32,
    dashes: Vec<(f32, &'static str)>,
    v0: f32,
    v1: f32,
    turn: f32,
    keys: Vec<Key>,
}

fn dir_name(tx: f32, ty: f32) -> &'static str {
    match ((ty > 0.5) as i8 - (ty < -0.5) as i8, (tx > 0.5) as i8 - (tx < -0.5) as i8) {
        (1, 0) => "F", (1, 1) => "FL", (1, -1) => "FR", (0, 1) => "L", (0, -1) => "R",
        (-1, 0) => "B", (-1, 1) => "BL", (-1, -1) => "BR", _ => "",
    }
}

fn words(d: &str) -> String {
    let mut o = Vec::new();
    if d.starts_with('F') { o.push("FORWARD") }
    if d.starts_with('B') { o.push("BACK") }
    if d.ends_with('L') { o.push("LEFT") }
    if d.ends_with('R') { o.push("RIGHT") }
    o.join("-")
}

fn norm2(v: [f32; 3]) -> f32 { v[0].hypot(v[1]) }

fn keys(frames: &[Frame]) -> Vec<Key> {
    frames.iter().filter(|f| f.car.fresh).map(|f| {
        let rb = f.car.rb.unwrap();
        let axis = |v: u8| ((v as f32 - 128.0) / 127.0).clamp(-1.0, 1.0);
        Key {
            t: f.time,
            p: [rb.location.x, rb.location.y, rb.location.z],
            v: rb.linear_velocity.map_or([0.0; 3], |v| [v.x, v.y, v.z]),
            q: [rb.rotation.x, rb.rotation.y, rb.rotation.z, rb.rotation.w],
            throttle: axis(f.car.throttle), steer: axis(f.car.steer),
            slide: f.car.handbrake, boosting: f.car.boost % 2 == 1,
        }
    }).collect()
}

fn find_chains(frames: &[Frame], source: &str) -> Vec<Chain> {
    // Dodge events: the activation counter becomes odd when a dodge starts.
    let mut chains: Vec<Vec<usize>> = Vec::new();
    for i in 1..frames.len() {
        let (a, b) = (&frames[i - 1], &frames[i]);
        if b.car.dodge == a.car.dodge || b.car.dodge % 2 == 0 { continue }
        let rb = b.car.rb.unwrap();
        let up = titan_extractor::axes(&rb.rotation).2[2];
        if rb.location.z > 50.0 || up < 0.7 { continue }
        match chains.last_mut() {
            Some(c) if b.time - frames[*c.last().unwrap()].time < MAX_GAP
                && b.time - frames[c[0]].time < MAX_CHAIN_SEC
                && frames[*c.last().unwrap()].car.jump == b.car.jump => c.push(i),
            _ => chains.push(vec![i]),
        }
    }
    chains.into_iter().filter(|c| c.len() >= 6).filter_map(|c| {
        let (t0, t1) = (frames[c[0]].time - LEAD, frames[*c.last().unwrap()].time + TAIL);
        let ks: Vec<Key> = keys(frames).into_iter().filter(|k| k.t >= t0 && k.t <= t1).collect();
        // Reject teleports, holes in the data and wall rides.
        if ks.len() < 20 || ks.windows(2).any(|w| {
            let d = ((w[1].p[0] - w[0].p[0]).powi(2) + (w[1].p[1] - w[0].p[1]).powi(2)).sqrt();
            let dt = w[1].t - w[0].t;
            dt > 0.2 || d > 2400.0 * dt + 60.0
        }) || ks.iter().any(|k| k.p[2] > 75.0) { return None }
        let start = ks[0].t;
        let heading = |k: &Key| k.v[1].atan2(k.v[0]);
        let turn: f32 = ks.windows(2).map(|w| {
            let d = heading(&w[1]) - heading(&w[0]);
            d.sin().atan2(d.cos())
        }).sum();
        let mean = |k: &[Key]| k.iter().map(|k| norm2(k.v)).sum::<f32>() / k.len() as f32;
        Some(Chain {
            source: source.to_string(), start,
            dashes: c.iter().map(|&i| (frames[i].time - start, dir_name(frames[i].car.torque[0], frames[i].car.torque[1]))).collect(),
            v0: mean(&ks[..3]), v1: mean(&ks[ks.len() - 3..]),
            turn: turn.to_degrees(), keys: ks,
        })
    }).collect()
}

/// Network timestamps are irregular: played back as they are, the car stutters. Rebuilds the time of each
/// update from the distance covered and the recorded speed, keeping the total duration.
fn retime(c: &mut Chain) {
    let old: Vec<f32> = c.keys.iter().map(|k| k.t).collect();
    let mut steps: Vec<f32> = c.keys.windows(2).map(|w| {
        let dt = w[1].t - w[0].t;
        let dist = (0..3).map(|i| (w[1].p[i] - w[0].p[i]).powi(2)).sum::<f32>().sqrt();
        let speed = (0..3).map(|i| ((w[0].v[i] + w[1].v[i]) / 2.0).powi(2)).sum::<f32>().sqrt();
        if speed > 300.0 { (dist / speed).clamp(0.002, 0.2) } else { dt }
    }).collect();
    let scale = (old[old.len() - 1] - old[0]) / steps.iter().sum::<f32>();
    steps.iter_mut().for_each(|x| *x *= scale);
    for (i, step) in steps.iter().enumerate() { c.keys[i + 1].t = c.keys[i].t + step }
    for d in &mut c.dashes {
        let t = d.0 + c.start;
        let i = old.partition_point(|&x| x <= t).clamp(1, old.len() - 1);
        let u = (t - old[i - 1]) / (old[i] - old[i - 1]).max(1e-6);
        d.0 = c.keys[i - 1].t + (c.keys[i].t - c.keys[i - 1].t) * u - c.start;
    }
}

/// Resamples with cubic Hermite positions (using recorded velocities) and normalised quaternion blending.
fn resample(c: &Chain) -> Vec<[f32; 17]> {
    let ks = &c.keys;
    let end = ks.last().unwrap().t - c.start;
    let mut out = Vec::new();
    let mut i = 0;
    for n in 0..=(end * FPS) as usize {
        let t = n as f32 / FPS;
        while i + 2 < ks.len() && ks[i + 1].t - c.start < t { i += 1 }
        let (a, b) = (&ks[i], &ks[i + 1]);
        let h = b.t - a.t;
        let u = ((t + c.start - a.t) / h).clamp(0.0, 1.0);
        let (u2, u3) = (u * u, u * u * u);
        let pos = |k: usize| (2.0 * u3 - 3.0 * u2 + 1.0) * a.p[k] + (u3 - 2.0 * u2 + u) * h * a.v[k]
            + (3.0 * u2 - 2.0 * u3) * b.p[k] + (u3 - u2) * h * b.v[k];
        let vel = |k: usize| a.v[k] + (b.v[k] - a.v[k]) * u;
        let dot: f32 = (0..4).map(|k| a.q[k] * b.q[k]).sum();
        let sg = if dot < 0.0 { -1.0 } else { 1.0 };
        let mut q = [0.0; 4];
        for k in 0..4 { q[k] = a.q[k] * (1.0 - u) + sg * b.q[k] * u }
        let l = q.iter().map(|x| x * x).sum::<f32>().sqrt();
        let (pitch, yaw, roll) = euler(&Quaternion { x: q[0] / l, y: q[1] / l, z: q[2] / l, w: q[3] / l });
        let near = if u < 0.5 { a } else { b };
        // While a dodge starts, show its direction on the stick and the jump button: that is what Titan pressed.
        let dash = c.dashes.iter().find(|d| t >= d.0 - 0.02 && t < d.0 + 0.06);
        let (sx, sy) = dash.map_or((near.steer, 0.0), |d| (
            if d.1.ends_with('L') { -1.0 } else if d.1.ends_with('R') { 1.0 } else { 0.0 },
            if d.1.starts_with('F') { 1.0 } else if d.1.starts_with('B') { -1.0 } else { 0.0 }));
        let r = |x: f32, m: f32| (x * m).round() / m;
        out.push([r(t, 1e4), r(pos(0), 10.0), r(pos(1), 10.0), r(pos(2), 10.0), r(pitch, 1e4), r(yaw, 1e4), r(roll, 1e4),
            vel(0).round(), vel(1).round(), vel(2).round(), r(near.throttle, 100.0), r(sx, 100.0), sy,
            dash.is_some() as u8 as f32, near.boosting as u8 as f32, near.slide as u8 as f32, 0.0]);
    }
    out
}

fn arg(name: &str, default: &str) -> String {
    let a: Vec<String> = std::env::args().collect();
    a.iter().position(|x| x == name).and_then(|i| a.get(i + 1)).cloned().unwrap_or(default.to_string())
}

fn main() {
    let (input, output, player) = (arg("--input", "replays"), arg("--output", "drills"), arg("--player", "Titan"));
    let mut files: Vec<PathBuf> = if Path::new(&input).is_file() { vec![input.clone().into()] } else {
        std::fs::read_dir(&input).expect("cannot read --input").flatten().map(|e| e.path())
            .filter(|p| p.extension().is_some_and(|e| e == "replay")).collect()
    };
    files.sort();
    let mut all: Vec<Chain> = Vec::new();
    for f in &files {
        let name = f.file_name().unwrap().to_string_lossy().to_string();
        let parsed = std::fs::read(f).map_err(|e| e.to_string())
            .and_then(|b| ParserBuilder::new(&b).must_parse_network_data().parse().map_err(|e| e.to_string()));
        match parsed {
            Ok(r) => {
                let c = find_chains(&read_player(&r, &player), &name);
                println!("{name}: {} chains", c.len());
                all.extend(c);
            }
            Err(e) => eprintln!("{name}: skipped ({e})"),
        }
    }
    let rate = |c: &Chain| c.dashes.len() as f32 / (c.dashes.last().unwrap().0 - c.dashes[0].0).max(0.3);
    let mut used: Vec<(String, f32)> = Vec::new();
    std::fs::create_dir_all(&output).expect("cannot create --output");
    // (file id, title, summary, filter, score)
    type Pick<'a> = (&'a str, &'a str, &'a str, Box<dyn Fn(&Chain) -> bool>, Box<dyn Fn(&Chain) -> f32>);
    let picks: Vec<Pick> = vec![
        ("titan_1_acceleration", "Titan: straight-line acceleration", "Going straight from cruising speed to supersonic with dashes.",
            Box::new(|c| c.turn.abs() < 30.0 && c.v0 < 1500.0), Box::new(|c| c.v1 - c.v0)),
        ("titan_2_supersonic", "Titan: staying supersonic", "Dashing non-stop at top speed.",
            Box::new(|c| c.turn.abs() < 40.0 && c.keys.iter().all(|k| norm2(k.v) > 1900.0)), Box::new(move |c| c.dashes.len() as f32 + rate(c))),
        ("titan_3_turn", "Titan: turning with dashes", "A tight turn made of side and forward dashes instead of a powerslide.",
            Box::new(|c| c.turn.abs() > 110.0 && c.keys.iter().all(|k| norm2(k.v) > 700.0)), Box::new(|c| c.v1 + 3.0 * c.turn.abs().min(200.0))),
        ("titan_4_longest", "Titan: the longest chain", "One jump, then only dashes.", Box::new(|_| true), Box::new(|c| c.dashes.len() as f32)),
    ];
    for (id, title, summary, keep, score) in &picks {
        let best = all.iter().filter(|c| keep(c) && !used.contains(&(c.source.clone(), c.start)))
            .max_by(|a, b| score(a).total_cmp(&score(b)));
        let Some(c) = best else { println!("{id}: no matching chain"); continue };
        used.push((c.source.clone(), c.start));
        let mut c = c.clone();
        retime(&mut c);
        let c = &c;
        let n = c.dashes.len();
        let drill = Drill {
            schema_version: 2, id: id.to_string(), name: format!("{title} ({n} dashes)"), kind: "titan",
            summary: summary.to_string(), source_replay: c.source.clone(),
            goal_speed: c.keys.iter().map(|k| norm2(k.v)).fold(0.0, f32::max).round(),
            steps: c.dashes.iter().enumerate().map(|(i, d)| Step {
                time: (d.0 * 1e4).round() / 1e4, label: format!("{}/{n}  {}", i + 1, words(d.1)), hint: String::new(), action: "dash", dir: d.1,
            }).collect(),
            frames: resample(c),
        };
        println!("{id}: {n} dashes, {:.0} -> {:.0} uu/s, turn {:.0} deg, {} at {:.1}s: {}", c.v0, c.v1, c.turn, c.source, c.start,
            c.dashes.iter().map(|d| d.1).collect::<Vec<_>>().join(" "));
        let json = serde_json::to_string(&drill).unwrap().replace("],[", "],\n[");
        std::fs::write(Path::new(&output).join(format!("{id}.json")), json).expect("cannot write drill");
    }
}
