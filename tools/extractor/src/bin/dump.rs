//! Research tool: every network frame of one player's car as CSV.
//! Usage: dump <replay> <player> <out.csv>
use boxcars::ParserBuilder;
use std::io::Write;

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let bytes = std::fs::read(&a[1]).unwrap();
    let r = ParserBuilder::new(&bytes).must_parse_network_data().parse().unwrap();
    let mut out = std::io::BufWriter::new(std::fs::File::create(&a[3]).unwrap());
    writeln!(out, "t,delta,fresh,sleep,x,y,z,qx,qy,qz,qw,vx,vy,vz,wx,wy,wz,thr,steer,hb,boostamt,boost,jump,djump,dodge,tx,ty,tz,bx,by,bz").unwrap();
    for f in titan_extractor::read_player(&r, &a[2]) {
        let c = f.car;
        let rb = c.rb.unwrap();
        let v = rb.linear_velocity.map_or([0.0; 3], |v| [v.x, v.y, v.z]);
        let w = rb.angular_velocity.map_or([0.0; 3], |v| [v.x, v.y, v.z]);
        let q = rb.rotation;
        writeln!(out, "{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}",
            f.time, f.delta, c.fresh as u8, rb.sleeping as u8, rb.location.x, rb.location.y, rb.location.z, q.x, q.y, q.z, q.w,
            v[0], v[1], v[2], w[0], w[1], w[2], c.throttle, c.steer, c.handbrake as u8, c.boost_amount, c.boost, c.jump, c.double_jump, c.dodge,
            c.torque[0], c.torque[1], c.torque[2], f.ball[0], f.ball[1], f.ball[2]).unwrap();
    }
    println!("players: {:?}", titan_extractor::player_names(&r));
}
