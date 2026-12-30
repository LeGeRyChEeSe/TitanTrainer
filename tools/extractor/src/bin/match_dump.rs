//! Research tool: every fresh state of every car and of the ball as CSV (id 0 = ball, then cars by name order).
//! Usage: match_dump <replay> <out.csv>
use boxcars::ParserBuilder;
use std::io::Write;

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let bytes = std::fs::read(&a[1]).unwrap();
    let r = ParserBuilder::new(&bytes).must_parse_network_data().parse().unwrap();
    let mut out = std::io::BufWriter::new(std::fs::File::create(&a[2]).unwrap());
    let names: Vec<String> = titan_extractor::player_names(&r).into_iter().collect();
    writeln!(out, "t,id,x,y,z,qx,qy,qz,qw,vx,vy,vz,wx,wy,wz,thr,steer,hb,boost,jump,djump,dodge,tx,ty").unwrap();
    for f in titan_extractor::read_match(&r) {
        let mut put = |id: usize, rb: &boxcars::RigidBody, tail: String| {
            let v = rb.linear_velocity.map_or([0.0; 3], |v| [v.x, v.y, v.z]);
            let w = rb.angular_velocity.map_or([0.0; 3], |v| [v.x, v.y, v.z]);
            let (p, q) = (rb.location, rb.rotation);
            writeln!(out, "{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}", f.time, id, p.x, p.y, p.z, q.x, q.y, q.z, q.w, v[0], v[1], v[2], w[0], w[1], w[2], tail).unwrap();
        };
        if let (Some(b), true) = (&f.ball, f.ball_fresh) { put(0, b, "128,128,0,0,0,0,0,0,0".into()) }
        for (n, c) in f.cars.iter().filter(|(_, c)| c.fresh) {
            let id = names.iter().position(|x| x == n).unwrap() + 1;
            put(id, &c.rb.unwrap(), format!("{},{},{},{},{},{},{},{},{}", c.throttle, c.steer, c.handbrake as u8, c.boost, c.jump, c.double_jump, c.dodge, c.torque[0], c.torque[1]));
        }
    }
    println!("players: {names:?}");
}
