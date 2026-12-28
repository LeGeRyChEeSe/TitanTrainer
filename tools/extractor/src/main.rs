use boxcars::{
    ActorId, Attribute, NetworkFrames, ParserBuilder, Quaternion, Replay, RigidBody,
};
use serde::Serialize;
use std::collections::HashMap;
use std::f32::consts::PI;
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, Serialize)]
struct Vec3 {
    x: f32,
    y: f32,
    z: f32,
}

#[derive(Debug, Clone, Serialize)]
struct DrillStep {
    time: f32,
    label: String,
    hint: String,
    action: String,
}

#[derive(Debug, Clone, Serialize)]
struct DrillFrame {
    t: f32,
    x: f32,
    y: f32,
    z: f32,
    pitch: f32,
    yaw: f32,
    roll: f32,
    vx: f32,
    vy: f32,
    vz: f32,
    boost: u8,
    throttle: f32,
    steer: f32,
    jump: bool,
    boosting: bool,
    handbrake: bool,
}

#[derive(Debug, Clone, Serialize)]
struct DrillFile {
    schema_version: u32,
    id: String,
    name: String,
    category: String,
    difficulty: String,
    source_replay: String,
    target_player: String,
    duration: f32,
    fps: u32,
    ball_start: Vec3,
    steps: Vec<DrillStep>,
    frames: Vec<DrillFrame>,
}

#[derive(Debug, Clone, Serialize)]
struct IndexEntry {
    id: String,
    file: String,
    name: String,
    category: String,
    difficulty: String,
    duration: f32,
    source_replay: String,
}

#[derive(Debug, Clone, Serialize)]
struct DrillIndex {
    schema_version: u32,
    target_player: String,
    drill_count: usize,
    drills: Vec<IndexEntry>,
}

#[derive(Debug, Clone)]
struct RawCarState {
    pri: Option<ActorId>,
    pos: [f32; 3],
    vel: [f32; 3],
    pitch: f32,
    yaw: f32,
    roll: f32,
    throttle: f32,
    steer: f32,
    handbrake: bool,
    boost: u8,
    boosting: bool,
    jumping: bool,
    dodging: bool,
}

impl Default for RawCarState {
    fn default() -> Self {
        Self {
            pri: None,
            pos: [0.0; 3],
            vel: [0.0; 3],
            pitch: 0.0,
            yaw: 0.0,
            roll: 0.0,
            throttle: 0.0,
            steer: 0.0,
            handbrake: false,
            boost: 33,
            boosting: false,
            jumping: false,
            dodging: false,
        }
    }
}

#[derive(Debug, Clone)]
struct Sample {
    time: f32,
    pos: [f32; 3],
    vel: [f32; 3],
    pitch: f32,
    yaw: f32,
    roll: f32,
    throttle: f32,
    steer: f32,
    handbrake: bool,
    boost: u8,
    boosting: bool,
    jump: bool,
    ball_pos: [f32; 3],
}

fn quat_to_euler(q: &Quaternion) -> (f32, f32, f32) {
    // Convert quaternion to (pitch, yaw, roll) in radians
    let (x, y, z, w) = (q.x, q.y, q.z, q.w);

    // Roll (X-axis rotation)
    let sinr_cosp = 2.0 * (w * x + y * z);
    let cosr_cosp = 1.0 - 2.0 * (x * x + y * y);
    let roll = sinr_cosp.atan2(cosr_cosp);

    // Pitch (Y-axis rotation)
    let sinp = 2.0 * (w * y - z * x);
    let pitch = if sinp.abs() >= 1.0 {
        (PI / 2.0).copysign(sinp)
    } else {
        sinp.asin()
    };

    // Yaw (Z-axis rotation)
    let siny_cosp = 2.0 * (w * z + x * y);
    let cosy_cosp = 1.0 - 2.0 * (y * y + z * z);
    let yaw = siny_cosp.atan2(cosy_cosp);

    (pitch, yaw, roll)
}

fn lerp(a: f32, b: f32, t: f32) -> f32 {
    a + (b - a) * t
}

fn lerp_angle(a: f32, b: f32, t: f32) -> f32 {
    let mut diff = b - a;
    while diff > PI {
        diff -= 2.0 * PI;
    }
    while diff < -PI {
        diff += 2.0 * PI;
    }
    a + diff * t
}

fn normalize_byte_input(v: u8) -> f32 {
    // Rocket League stores ReplicatedThrottle/Steer as 0..255 with 128 = neutral
    ((v as f32) - 128.0) / 127.0
}

fn speed_2d(vel: &[f32; 3]) -> f32 {
    (vel[0] * vel[0] + vel[1] * vel[1]).sqrt()
}

fn dist_3d(a: &[f32; 3], b: &[f32; 3]) -> f32 {
    let dx = a[0] - b[0];
    let dy = a[1] - b[1];
    let dz = a[2] - b[2];
    (dx * dx + dy * dy + dz * dz).sqrt()
}

fn apply_rigid_body(state: &mut RawCarState, rb: &RigidBody) {
    state.pos = [rb.location.x, rb.location.y, rb.location.z];
    let (pitch, yaw, roll) = quat_to_euler(&rb.rotation);
    state.pitch = pitch;
    state.yaw = yaw;
    state.roll = roll;
    if let Some(lv) = rb.linear_velocity {
        state.vel = [lv.x, lv.y, lv.z];
    }
}

fn extract_samples(replay: &Replay, target_player: &str) -> Vec<Sample> {
    let Some(network): Option<&NetworkFrames> = replay.network_frames.as_ref() else {
        return Vec::new();
    };

    let objects = &replay.objects;
    let names = &replay.names;

    let mut actor_obj_names: HashMap<ActorId, String> = HashMap::new();
    let mut pri_names: HashMap<ActorId, String> = HashMap::new();
    let mut cars: HashMap<ActorId, RawCarState> = HashMap::new();
    let mut ball_id: Option<ActorId> = None;
    let mut ball_pos: [f32; 3] = [0.0, 0.0, 92.75];

    // Component -> Car mapping
    let mut boost_comp_to_car: HashMap<ActorId, ActorId> = HashMap::new();
    let mut jump_comp_to_car: HashMap<ActorId, ActorId> = HashMap::new();
    let mut dodge_comp_to_car: HashMap<ActorId, ActorId> = HashMap::new();

    let target_lower = target_player.to_lowercase();
    let mut samples: Vec<Sample> = Vec::new();
    let mut debug_pri = 0_usize;
    let mut debug_car = 0_usize;
    let debug = std::env::var("TT_DEBUG").is_ok();

    for frame in &network.frames {
        // 1. Track newly spawned actors
        for new_actor in &frame.new_actors {
            let obj_name = objects
                .get(new_actor.object_id.0 as usize)
                .cloned()
                .unwrap_or_default();
            actor_obj_names.insert(new_actor.actor_id, obj_name.clone());

            if debug && obj_name.contains("PRI") && debug_pri < 5 {
                println!("  [DBG] new PRI {:?} -> {}", new_actor.actor_id, obj_name);
                debug_pri += 1;
            }
            if debug && obj_name.contains("Car") && debug_car < 5 {
                println!("  [DBG] new Car {:?} -> {}", new_actor.actor_id, obj_name);
                debug_car += 1;
            }

            if obj_name.contains("Archetypes.Car.Car_") || obj_name.contains("Car_TA") {
                cars.entry(new_actor.actor_id).or_default();
            } else if obj_name.contains("Archetypes.Ball.") || obj_name.contains("Ball_TA") {
                ball_id = Some(new_actor.actor_id);
            }
        }

        // 2. Remove deleted actors
        for deleted in &frame.deleted_actors {
            if let Some(obj_name) = actor_obj_names.remove(deleted) {
                if obj_name.contains("Archetypes.Car.Car_") || obj_name.contains("Car_TA") {
                    cars.remove(deleted);
                }
            }
            if ball_id == Some(*deleted) {
                ball_id = None;
            }
            boost_comp_to_car.remove(deleted);
            jump_comp_to_car.remove(deleted);
            dodge_comp_to_car.remove(deleted);
        }

        // 3. Apply attribute updates
        for upd in &frame.updated_actors {
            let Some(obj_name) = actor_obj_names.get(&upd.actor_id) else {
                continue;
            };
            let attr_name = objects
                .get(upd.object_id.0 as usize)
                .map(|s| s.as_str())
                .unwrap_or("");

            // PRI player name
            if obj_name.contains("PRI_TA") && attr_name.ends_with("PlayerName") {
                if let Attribute::String(ref name) = upd.attribute {
                    pri_names.insert(upd.actor_id, name.clone());
                }
                continue;
            }

            // Ball state
            if ball_id == Some(upd.actor_id) && attr_name.ends_with("ReplicatedRBState") {
                if let Attribute::RigidBody(ref rb) = upd.attribute {
                    ball_pos = [rb.location.x, rb.location.y, rb.location.z];
                }
                continue;
            }

            // Car attributes
            if obj_name.contains("Archetypes.Car.Car_") || obj_name.contains("Car_TA") {
                let car = cars.entry(upd.actor_id).or_default();
                if attr_name.ends_with("PlayerReplicationInfo") {
                    if let Attribute::ActiveActor(ref aa) = upd.attribute {
                        if aa.active {
                            car.pri = Some(aa.actor);
                        }
                    }
                } else if attr_name.ends_with("ReplicatedRBState") {
                    if let Attribute::RigidBody(ref rb) = upd.attribute {
                        apply_rigid_body(car, rb);
                    }
                } else if attr_name.ends_with("ReplicatedThrottle") {
                    if let Attribute::Byte(v) = upd.attribute {
                        car.throttle = normalize_byte_input(v);
                    }
                } else if attr_name.ends_with("ReplicatedSteer") {
                    if let Attribute::Byte(v) = upd.attribute {
                        car.steer = normalize_byte_input(v);
                    }
                } else if attr_name.ends_with("bReplicatedHandbrake") {
                    if let Attribute::Boolean(v) = upd.attribute {
                        car.handbrake = v;
                    }
                }
                continue;
            }

            // CarComponent_Boost
            if obj_name.contains("CarComponent_Boost") {
                if attr_name.ends_with("Vehicle") {
                    if let Attribute::ActiveActor(ref aa) = upd.attribute {
                        if aa.active {
                            boost_comp_to_car.insert(upd.actor_id, aa.actor);
                        }
                    }
                } else if let Some(&car_id) = boost_comp_to_car.get(&upd.actor_id) {
                    if let Some(car) = cars.get_mut(&car_id) {
                        if attr_name.ends_with("ReplicatedBoost") {
                            if let Attribute::ReplicatedBoost(ref rb) = upd.attribute {
                                let pct = (rb.boost_amount as f32 / 255.0 * 100.0).round() as u8;
                                car.boost = pct.min(100);
                            }
                        } else if attr_name.ends_with("ReplicatedBoostAmount") {
                            if let Attribute::Byte(v) = upd.attribute {
                                let pct = (v as f32 / 255.0 * 100.0).round() as u8;
                                car.boost = pct.min(100);
                            }
                        } else if attr_name.ends_with("ReplicatedActive") {
                            match upd.attribute {
                                Attribute::Byte(v) => car.boosting = (v % 2) == 1,
                                Attribute::Boolean(v) => car.boosting = v,
                                _ => {}
                            }
                        }
                    }
                }
                continue;
            }

            // CarComponent_Jump / DoubleJump
            if obj_name.contains("CarComponent_Jump")
                || obj_name.contains("CarComponent_DoubleJump")
            {
                if attr_name.ends_with("Vehicle") {
                    if let Attribute::ActiveActor(ref aa) = upd.attribute {
                        if aa.active {
                            jump_comp_to_car.insert(upd.actor_id, aa.actor);
                        }
                    }
                } else if attr_name.ends_with("ReplicatedActive") {
                    if let Some(&car_id) = jump_comp_to_car.get(&upd.actor_id) {
                        if let Some(car) = cars.get_mut(&car_id) {
                            match upd.attribute {
                                Attribute::Byte(v) => car.jumping = (v % 2) == 1,
                                Attribute::Boolean(v) => car.jumping = v,
                                _ => {}
                            }
                        }
                    }
                }
                continue;
            }

            // CarComponent_Dodge
            if obj_name.contains("CarComponent_Dodge") {
                if attr_name.ends_with("Vehicle") {
                    if let Attribute::ActiveActor(ref aa) = upd.attribute {
                        if aa.active {
                            dodge_comp_to_car.insert(upd.actor_id, aa.actor);
                        }
                    }
                } else if attr_name.ends_with("ReplicatedActive") {
                    if let Some(&car_id) = dodge_comp_to_car.get(&upd.actor_id) {
                        if let Some(car) = cars.get_mut(&car_id) {
                            match upd.attribute {
                                Attribute::Byte(v) => car.dodging = (v % 2) == 1,
                                Attribute::Boolean(v) => car.dodging = v,
                                _ => {}
                            }
                        }
                    }
                }
                continue;
            }

            let _ = names;
        }

        // 4. Locate target player's car for this frame
        let mut target_car: Option<&RawCarState> = None;
        for car in cars.values() {
            if let Some(pri) = car.pri {
                if let Some(name) = pri_names.get(&pri) {
                    if name.to_lowercase().contains(&target_lower) {
                        target_car = Some(car);
                        break;
                    }
                }
            }
        }

        if let Some(car) = target_car {
            // Skip uninitialized origin frames
            if car.pos[0].abs() < 1.0 && car.pos[1].abs() < 1.0 && car.pos[2].abs() < 1.0 {
                continue;
            }
            samples.push(Sample {
                time: frame.time,
                pos: car.pos,
                vel: car.vel,
                pitch: car.pitch,
                yaw: car.yaw,
                roll: car.roll,
                throttle: car.throttle,
                steer: car.steer,
                handbrake: car.handbrake,
                boost: car.boost,
                boosting: car.boosting,
                jump: car.jumping || car.dodging,
                ball_pos,
            });
        }
    }

    if debug {
        println!(
            "  [DBG] frames={} pri_names={:?} remaining_cars={}",
            network.frames.len(),
            pri_names,
            cars.len()
        );
    }

    samples
}

fn resample_segment(segment: &[Sample], target_fps: u32) -> Vec<DrillFrame> {
    if segment.len() < 2 {
        return Vec::new();
    }
    let t0 = segment[0].time;
    let duration = segment.last().unwrap().time - t0;
    if duration <= 0.1 {
        return Vec::new();
    }

    let step = 1.0 / (target_fps as f32);
    let mut frames = Vec::new();
    let mut t = 0.0_f32;
    let mut idx = 0_usize;

    while t <= duration {
        let abs_t = t0 + t;
        while idx + 1 < segment.len() && segment[idx + 1].time < abs_t {
            idx += 1;
        }
        let a = &segment[idx];
        let b = segment.get(idx + 1).unwrap_or(a);
        let span = (b.time - a.time).max(1e-5);
        let alpha = ((abs_t - a.time) / span).clamp(0.0, 1.0);

        frames.push(DrillFrame {
            t: (t * 1000.0).round() / 1000.0,
            x: lerp(a.pos[0], b.pos[0], alpha),
            y: lerp(a.pos[1], b.pos[1], alpha),
            z: lerp(a.pos[2], b.pos[2], alpha),
            pitch: lerp_angle(a.pitch, b.pitch, alpha),
            yaw: lerp_angle(a.yaw, b.yaw, alpha),
            roll: lerp_angle(a.roll, b.roll, alpha),
            vx: lerp(a.vel[0], b.vel[0], alpha),
            vy: lerp(a.vel[1], b.vel[1], alpha),
            vz: lerp(a.vel[2], b.vel[2], alpha),
            boost: if alpha < 0.5 { a.boost } else { b.boost },
            throttle: lerp(a.throttle, b.throttle, alpha),
            steer: lerp(a.steer, b.steer, alpha),
            jump: if alpha < 0.5 { a.jump } else { b.jump },
            boosting: if alpha < 0.5 { a.boosting } else { b.boosting },
            handbrake: if alpha < 0.5 { a.handbrake } else { b.handbrake },
        });

        t += step;
    }

    frames
}

fn build_steps(frames: &[DrillFrame], category: &str) -> Vec<DrillStep> {
    let mut steps: Vec<DrillStep> = Vec::new();
    let mut last_step_t = -10.0_f32;

    if let Some(first) = frames.first() {
        let hint = if category == "kickoff" {
            "Align with the ball line and prepare full boost."
        } else if category == "turn" {
            "Feather powerslide to snap your nose toward the exit line."
        } else {
            "Match starting speed and angle along the cyan trajectory."
        };
        steps.push(DrillStep {
            time: first.t,
            label: "Start Alignment".to_string(),
            hint: hint.to_string(),
            action: if first.boosting { "boost" } else { "throttle" }.to_string(),
        });
        last_step_t = first.t;
    }

    let mut prev_jump = false;
    let mut prev_handbrake = false;
    let mut prev_boost = false;

    for f in frames {
        if f.t - last_step_t < 0.25 {
            prev_jump = f.jump;
            prev_handbrake = f.handbrake;
            prev_boost = f.boosting;
            continue;
        }

        if f.jump && !prev_jump {
            let label = if f.z > 65.0 {
                "Flip / Aerial Adjustment"
            } else {
                "Jump / Speedflip"
            };
            steps.push(DrillStep {
                time: f.t,
                label: label.to_string(),
                hint: "Press Jump cleanly and mirror the ghost pitch/yaw.".to_string(),
                action: "jump".to_string(),
            });
            last_step_t = f.t;
        } else if f.handbrake && !prev_handbrake {
            steps.push(DrillStep {
                time: f.t,
                label: "Powerslide Drift".to_string(),
                hint: "Hold Powerslide briefly to keep momentum through the turn.".to_string(),
                action: "handbrake".to_string(),
            });
            last_step_t = f.t;
        } else if f.boosting && !prev_boost && f.boost > 5 {
            steps.push(DrillStep {
                time: f.t,
                label: "Boost Burst".to_string(),
                hint: "Feather Boost along the line to reach supersonic faster.".to_string(),
                action: "boost".to_string(),
            });
            last_step_t = f.t;
        }

        prev_jump = f.jump;
        prev_handbrake = f.handbrake;
        prev_boost = f.boosting;
    }

    // Ensure at least a finish checkpoint
    if let Some(last) = frames.last() {
        if steps.len() < 2 || (last.t - last_step_t) > 0.35 {
            steps.push(DrillStep {
                time: (last.t - 0.1).max(0.0),
                label: "Clean Recovery".to_string(),
                hint: "Land smoothly on all four wheels facing your velocity.".to_string(),
                action: "recover".to_string(),
            });
        }
    }

    steps
}

fn is_kickoff_spawn(pos: &[f32; 3], ball_pos: &[f32; 3]) -> bool {
    let ball_centered = ball_pos[0].abs() < 40.0 && ball_pos[1].abs() < 40.0;
    if !ball_centered {
        return false;
    }
    let y = pos[1].abs();
    let x = pos[0].abs();
    // Standard Rocket League kickoff distances
    (y > 2400.0 && y < 4800.0) && (x < 2200.0) && pos[2] < 80.0
}

fn segment_drills(
    samples: &[Sample],
    source_replay: &str,
    target_player: &str,
) -> Vec<DrillFile> {
    if samples.len() < 15 {
        return Vec::new();
    }

    let mut drills: Vec<DrillFile> = Vec::new();
    let base_stem = Path::new(source_replay)
        .file_stem()
        .and_then(|s| s.to_str())
        .unwrap_or("replay")
        .chars()
        .take(8)
        .collect::<String>();

    // Split continuous samples whenever there's a teleport (goal reset / kickoff reset)
    let mut chunks: Vec<&[Sample]> = Vec::new();
    let mut start = 0_usize;
    for i in 1..samples.len() {
        let dt = samples[i].time - samples[i - 1].time;
        let d = dist_3d(&samples[i].pos, &samples[i - 1].pos);
        if dt > 0.6 || d > 550.0 {
            if i - start >= 18 {
                chunks.push(&samples[start..i]);
            }
            start = i;
        }
    }
    if samples.len() - start >= 18 {
        chunks.push(&samples[start..]);
    }

    let mut count = 1_usize;
    for chunk in chunks {
        let t_start = chunk[0].time;
        let total_dur = chunk.last().unwrap().time - t_start;
        if total_dur < 1.2 {
            continue;
        }

        // Slide in 2.2s–2.8s digestible windows inside each chunk
        let win_dur = 2.4_f32;
        let mut cursor_idx = 0_usize;
        while cursor_idx < chunk.len() {
            let win_t0 = chunk[cursor_idx].time;
            let mut end_idx = cursor_idx;
            while end_idx < chunk.len() && chunk[end_idx].time - win_t0 < win_dur {
                end_idx += 1;
            }
            let slice = &chunk[cursor_idx..end_idx];
            if slice.len() < 16 {
                break;
            }
            let slice_dur = slice.last().unwrap().time - slice[0].time;
            if slice_dur < 1.2 {
                break;
            }

            let avg_speed: f32 =
                slice.iter().map(|s| speed_2d(&s.vel)).sum::<f32>() / (slice.len() as f32);
            let jump_count = slice
                .windows(2)
                .filter(|w| w[1].jump && !w[0].jump)
                .count();
            let handbrake_count = slice
                .windows(2)
                .filter(|w| w[1].handbrake && !w[0].handbrake)
                .count();
            let max_z = slice.iter().map(|s| s.pos[2]).fold(0.0_f32, f32::max);

            let (category, title_prefix, difficulty) =
                if is_kickoff_spawn(&slice[0].pos, &slice[0].ball_pos) {
                    ("kickoff", "Kickoff Speed Sequence", "medium")
                } else if handbrake_count > 0 {
                    ("turn", "Powerslide Recovery Turn", "easy")
                } else if jump_count >= 2 && max_z < 350.0 {
                    ("dash", "Chain Dash / Wavedash", "hard")
                } else if max_z > 320.0 {
                    ("recovery", "Wall / Air Recovery", "hard")
                } else {
                    ("speed", "Supersonic Approach", "easy")
                };

            // Only keep active movement segments
            if avg_speed > 350.0 || category == "kickoff" {
                let frames = resample_segment(slice, 60);
                if frames.len() >= 30 {
                    let steps = build_steps(&frames, category);
                    let id = format!("{}_{}_{:02}", target_player.to_lowercase(), category, count);
                    let name = format!("{} #{} ({})", title_prefix, count, base_stem);
                    let dur = frames.last().unwrap().t;
                    let bp = slice[0].ball_pos;
                    drills.push(DrillFile {
                        schema_version: 1,
                        id,
                        name,
                        category: category.to_string(),
                        difficulty: difficulty.to_string(),
                        source_replay: source_replay.to_string(),
                        target_player: target_player.to_string(),
                        duration: (dur * 100.0).round() / 100.0,
                        fps: 60,
                        ball_start: Vec3 {
                            x: bp[0],
                            y: bp[1],
                            z: bp[2],
                        },
                        steps,
                        frames,
                    });
                    count += 1;
                }
            }

            if drills.len() >= 12 {
                return drills;
            }

            // Advance window with slight overlap for variety
            let next_t = win_t0 + 2.0;
            let mut next_idx = cursor_idx + 1;
            while next_idx < chunk.len() && chunk[next_idx].time < next_t {
                next_idx += 1;
            }
            if next_idx == cursor_idx {
                break;
            }
            cursor_idx = next_idx;
        }
    }

    drills
}

fn parse_args() -> (PathBuf, PathBuf, String) {
    let args: Vec<String> = std::env::args().collect();
    let mut input = PathBuf::from("replays");
    let mut output = PathBuf::from("drills");
    let mut player = "Titan".to_string();

    let mut i = 1;
    while i < args.len() {
        match args[i].as_str() {
            "--input" | "-i" => {
                if let Some(v) = args.get(i + 1) {
                    input = PathBuf::from(v);
                    i += 1;
                }
            }
            "--output" | "-o" => {
                if let Some(v) = args.get(i + 1) {
                    output = PathBuf::from(v);
                    i += 1;
                }
            }
            "--player" | "-p" => {
                if let Some(v) = args.get(i + 1) {
                    player = v.clone();
                    i += 1;
                }
            }
            _ => {}
        }
        i += 1;
    }

    (input, output, player)
}

fn main() {
    let (input_path, output_dir, target_player) = parse_args();

    let mut replay_files: Vec<PathBuf> = Vec::new();
    if input_path.is_file() {
        replay_files.push(input_path.clone());
    } else if input_path.is_dir() {
        if let Ok(entries) = fs::read_dir(&input_path) {
            for entry in entries.flatten() {
                let p = entry.path();
                if p.extension().and_then(|e| e.to_str()) == Some("replay") {
                    replay_files.push(p);
                }
            }
        }
    }
    replay_files.sort();

    if replay_files.is_empty() {
        eprintln!("No .replay files found at {:?}", input_path);
        std::process::exit(1);
    }

    fs::create_dir_all(&output_dir).expect("Failed to create output directory");

    let mut all_entries: Vec<IndexEntry> = Vec::new();

    for replay_path in &replay_files {
        let file_name = replay_path
            .file_name()
            .and_then(|s| s.to_str())
            .unwrap_or("unknown.replay");
        println!("Parsing {} ...", file_name);

        let bytes = match fs::read(replay_path) {
            Ok(b) => b,
            Err(e) => {
                eprintln!("  [ERR] Failed to read {}: {}", file_name, e);
                continue;
            }
        };

        let replay = match ParserBuilder::new(&bytes)
            .must_parse_network_data()
            .parse()
        {
            Ok(r) => r,
            Err(e) => {
                eprintln!("  [ERR] boxcars failed to parse {}: {:?}", file_name, e);
                continue;
            }
        };

        let samples = extract_samples(&replay, &target_player);
        println!(
            "  Extracted {} raw samples for player '{}'",
            samples.len(),
            target_player
        );

        let drills = segment_drills(&samples, file_name, &target_player);
        println!("  Generated {} drills", drills.len());

        for drill in drills {
            let out_file = format!("{}.json", drill.id);
            let out_path = output_dir.join(&out_file);
            let json = serde_json::to_string_pretty(&drill).expect("Failed to serialize drill");
            fs::write(&out_path, json).expect("Failed to write drill JSON");

            all_entries.push(IndexEntry {
                id: drill.id,
                file: out_file,
                name: drill.name,
                category: drill.category,
                difficulty: drill.difficulty,
                duration: drill.duration,
                source_replay: drill.source_replay,
            });
        }
    }

    let index = DrillIndex {
        schema_version: 1,
        target_player,
        drill_count: all_entries.len(),
        drills: all_entries,
    };
    let index_json = serde_json::to_string_pretty(&index).expect("Failed to serialize index");
    fs::write(output_dir.join("index.json"), index_json).expect("Failed to write index.json");

    println!(
        "Done! Exported {} total drills to {:?}",
        index.drill_count, output_dir
    );
}
