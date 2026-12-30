//! Reads one player's car out of a replay, frame by frame, without interpretation.
use boxcars::{ActorId, Attribute, Quaternion, Replay, RigidBody};
use std::collections::{BTreeSet, HashMap};

#[derive(Clone)]
pub struct Car {
    pri: Option<ActorId>,
    pub rb: Option<RigidBody>,
    pub throttle: u8,
    pub steer: u8,
    pub handbrake: bool,
    pub boost_amount: u8,
    /// Component activation counters: odd = active, and every change is an event.
    pub boost: u8,
    pub jump: u8,
    pub double_jump: u8,
    pub dodge: u8,
    /// Dodge torque in car space: x > 0 = left, y > 0 = forward.
    pub torque: [f32; 3],
    /// True when this frame carried a new physics state (about half of them do).
    pub fresh: bool,
}

pub struct Frame {
    pub time: f32,
    pub delta: f32,
    pub car: Car,
    pub ball: [f32; 3],
}

/// Unreal axes from a replay quaternion: (forward, right, up).
pub fn axes(q: &Quaternion) -> ([f32; 3], [f32; 3], [f32; 3]) {
    let (x, y, z, w) = (q.x, q.y, q.z, q.w);
    (
        [1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y + z * w), 2.0 * (x * z - y * w)],
        [2.0 * (x * y - z * w), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z + x * w)],
        [2.0 * (x * z + y * w), 2.0 * (y * z - x * w), 1.0 - 2.0 * (x * x + y * y)],
    )
}

/// (pitch, yaw, roll) in radians, Unreal rotator convention: pitch > 0 nose up, roll > 0 right side down.
pub fn euler(q: &Quaternion) -> (f32, f32, f32) {
    let (f, r, u) = axes(q);
    (f[2].clamp(-1.0, 1.0).asin(), f[1].atan2(f[0]), (-r[2]).atan2(u[2]))
}

pub fn player_names(replay: &Replay) -> BTreeSet<String> {
    let mut out = BTreeSet::new();
    if let Some(n) = &replay.network_frames {
        for f in &n.frames {
            for u in &f.updated_actors {
                if let Attribute::String(s) = &u.attribute {
                    if replay.objects[u.object_id.0 as usize].ends_with(":PlayerName") {
                        out.insert(s.clone());
                    }
                }
            }
        }
    }
    out
}

/// One network frame of a whole match: every named car, and the ball when it has a state.
pub struct MatchFrame {
    pub time: f32,
    pub delta: f32,
    pub cars: Vec<(String, Car)>,
    pub ball: Option<RigidBody>,
    pub ball_fresh: bool,
}

pub fn read_player(replay: &Replay, player: &str) -> Vec<Frame> {
    let who = player.to_lowercase();
    read_match(replay).into_iter().filter_map(|f| {
        let ball = f.ball.map_or([0.0; 3], |b| [b.location.x, b.location.y, b.location.z]);
        let car = f.cars.into_iter().find(|(n, _)| n.to_lowercase().contains(&who))?.1;
        Some(Frame { time: f.time, delta: f.delta, car, ball })
    }).collect()
}

pub fn read_match(replay: &Replay) -> Vec<MatchFrame> {
    let mut kind: HashMap<ActorId, &str> = HashMap::new();
    let mut names: HashMap<ActorId, String> = HashMap::new();
    let mut cars: HashMap<ActorId, Car> = HashMap::new();
    let mut owner: HashMap<ActorId, ActorId> = HashMap::new();
    let mut ball: Option<RigidBody> = None;
    let mut out = Vec::new();
    let Some(net) = &replay.network_frames else { return out };
    for f in &net.frames {
        let mut ball_fresh = false;
        for c in cars.values_mut() {
            c.fresh = false;
        }
        for d in &f.deleted_actors {
            kind.remove(d);
            cars.remove(d);
            owner.remove(d);
        }
        for n in &f.new_actors {
            let k = replay.objects[n.object_id.0 as usize].as_str();
            if k.starts_with("Archetypes.Car.Car_") {
                cars.insert(n.actor_id, Car {
                    pri: None, rb: None, throttle: 128, steer: 128, handbrake: false, boost_amount: 85,
                    boost: 0, jump: 0, double_jump: 0, dodge: 0, torque: [0.0; 3], fresh: false,
                });
            }
            kind.insert(n.actor_id, k);
        }
        for u in &f.updated_actors {
            let Some(k) = kind.get(&u.actor_id).copied() else { continue };
            let at = replay.objects[u.object_id.0 as usize].as_str();
            match &u.attribute {
                Attribute::String(s) if at.ends_with(":PlayerName") => { names.insert(u.actor_id, s.clone()); }
                Attribute::ActiveActor(x) if at.ends_with(":Vehicle") => { owner.insert(u.actor_id, x.actor); }
                Attribute::RigidBody(rb) if k.contains("Ball") => { ball = Some(*rb); ball_fresh = true; }
                _ => {}
            }
            if let Some(c) = cars.get_mut(&u.actor_id) {
                match &u.attribute {
                    Attribute::ActiveActor(x) if at.ends_with(":PlayerReplicationInfo") => c.pri = Some(x.actor),
                    Attribute::RigidBody(rb) => {
                        c.rb = Some(*rb);
                        c.fresh = true;
                    }
                    Attribute::Byte(v) if at.ends_with(":ReplicatedThrottle") => c.throttle = *v,
                    Attribute::Byte(v) if at.ends_with(":ReplicatedSteer") => c.steer = *v,
                    Attribute::Boolean(v) if at.ends_with(":bReplicatedHandbrake") => c.handbrake = *v,
                    _ => {}
                }
            } else if let Some(c) = owner.get(&u.actor_id).and_then(|o| cars.get_mut(o)) {
                match &u.attribute {
                    Attribute::Byte(v) if at.ends_with(":ReplicatedActive") => {
                        if k.contains("DoubleJump") { c.double_jump = *v }
                        else if k.contains("Jump") { c.jump = *v }
                        else if k.contains("Dodge") { c.dodge = *v }
                        else if k.contains("Boost") { c.boost = *v }
                    }
                    Attribute::ReplicatedBoost(b) => c.boost_amount = b.boost_amount,
                    Attribute::Byte(v) if at.ends_with(":ReplicatedBoostAmount") => c.boost_amount = *v,
                    Attribute::Location(v) if at.contains("DodgeTorque") => c.torque = [v.x, v.y, v.z],
                    _ => {}
                }
            }
        }
        let named = cars.values().filter(|c| c.rb.is_some())
            .filter_map(|c| Some((names.get(&c.pri?)?.clone(), c.clone()))).collect();
        out.push(MatchFrame { time: f.time, delta: f.delta, cars: named, ball, ball_fresh });
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn quat(axis: [f32; 3], deg: f32) -> Quaternion {
        let (s, c) = (deg.to_radians() / 2.0).sin_cos();
        Quaternion { x: axis[0] * s, y: axis[1] * s, z: axis[2] * s, w: c }
    }

    #[test]
    fn nose_up_is_positive_pitch() {
        // Rotating forward (+X) towards up (+Z) is a negative turn about +Y.
        let (p, y, r) = euler(&quat([0.0, 1.0, 0.0], -30.0));
        assert!((p.to_degrees() - 30.0).abs() < 0.01 && y.abs() < 0.01 && r.abs() < 0.01);
    }

    #[test]
    fn right_side_down_is_positive_roll() {
        let q = quat([1.0, 0.0, 0.0], -20.0);
        assert!(axes(&q).1[2] < 0.0, "right axis must point down");
        assert!((euler(&q).2.to_degrees() - 20.0).abs() < 0.01);
    }
}
