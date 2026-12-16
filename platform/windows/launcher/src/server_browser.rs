use crate::profile::FavoriteServer;
use std::collections::HashMap;
use std::net::{SocketAddr, UdpSocket};
use std::time::{Duration, Instant};

const A2S_INFO_REQUEST: &[u8] = b"\xFF\xFF\xFF\xFFTSource Engine Query\x00";

#[derive(Debug, Clone)]
pub struct ServerEntry {
    pub address: String,
    pub name: String,
    pub map: String,
    pub game: String,
    pub players: u8,
    pub max_players: u8,
    pub ping_ms: Option<u32>,
    pub is_lan: bool,
    pub is_favorite: bool,
    pub password_protected: bool,
    pub reachable: bool,
}

fn read_cstring(data: &[u8], cursor: &mut usize) -> String {
    if *cursor >= data.len() {
        return String::new();
    }
    let start = *cursor;
    while *cursor < data.len() && data[*cursor] != 0 {
        *cursor += 1;
    }
    let s = String::from_utf8_lossy(&data[start..*cursor]).into_owned();
    if *cursor < data.len() && data[*cursor] == 0 {
        *cursor += 1;
    }
    s
}

fn read_u8(data: &[u8], cursor: &mut usize) -> Option<u8> {
    if *cursor < data.len() {
        let v = data[*cursor];
        *cursor += 1;
        Some(v)
    } else {
        None
    }
}

fn read_u16_le(data: &[u8], cursor: &mut usize) -> Option<u16> {
    if *cursor + 2 <= data.len() {
        let v = u16::from_le_bytes([data[*cursor], data[*cursor + 1]]);
        *cursor += 2;
        Some(v)
    } else {
        None
    }
}

enum PacketKind {
    Challenge([u8; 4]),
    Info(ServerEntry),
}

fn parse_a2s_packet(
    buf: &[u8],
    addr: SocketAddr,
    ping_ms: u32,
    is_lan: bool,
) -> Option<PacketKind> {
    if buf.len() < 5 || buf[0..4] != [0xFF, 0xFF, 0xFF, 0xFF] {
        return None;
    }

    let header = buf[4];
    let mut cursor = 5;

    if header == 0x41 && buf.len() >= 9 {
        let challenge = [buf[5], buf[6], buf[7], buf[8]];
        return Some(PacketKind::Challenge(challenge));
    }

    if header == 0x49 {
        // Modern Source / GoldSrc A2S_INFO ('I')
        let _protocol = read_u8(buf, &mut cursor)?;
        let name = read_cstring(buf, &mut cursor);
        let map = read_cstring(buf, &mut cursor);
        let folder = read_cstring(buf, &mut cursor);
        let game = read_cstring(buf, &mut cursor);
        let _app_id = read_u16_le(buf, &mut cursor)?;
        let players = read_u8(buf, &mut cursor)?;
        let max_players = read_u8(buf, &mut cursor)?;
        let _bots = read_u8(buf, &mut cursor).unwrap_or(0);
        let _server_type = read_u8(buf, &mut cursor).unwrap_or(0);
        let _env = read_u8(buf, &mut cursor).unwrap_or(0);
        let visibility = read_u8(buf, &mut cursor).unwrap_or(0);

        return Some(PacketKind::Info(ServerEntry {
            address: addr.to_string(),
            name: if name.is_empty() {
                addr.to_string()
            } else {
                name
            },
            map,
            game: if game.is_empty() { folder } else { game },
            players,
            max_players,
            ping_ms: Some(ping_ms),
            is_lan,
            is_favorite: false,
            password_protected: visibility != 0,
            reachable: true,
        }));
    }

    if header == 0x6D {
        // Legacy GoldSrc A2S_INFO ('m')
        let _server_addr = read_cstring(buf, &mut cursor);
        let name = read_cstring(buf, &mut cursor);
        let map = read_cstring(buf, &mut cursor);
        let folder = read_cstring(buf, &mut cursor);
        let game = read_cstring(buf, &mut cursor);
        let players = read_u8(buf, &mut cursor)?;
        let max_players = read_u8(buf, &mut cursor)?;
        let _protocol = read_u8(buf, &mut cursor).unwrap_or(0);
        let _server_type = read_u8(buf, &mut cursor).unwrap_or(0);
        let _env = read_u8(buf, &mut cursor).unwrap_or(0);
        let visibility = read_u8(buf, &mut cursor).unwrap_or(0);

        return Some(PacketKind::Info(ServerEntry {
            address: addr.to_string(),
            name: if name.is_empty() {
                addr.to_string()
            } else {
                name
            },
            map,
            game: if game.is_empty() { folder } else { game },
            players,
            max_players,
            ping_ms: Some(ping_ms),
            is_lan,
            is_favorite: false,
            password_protected: visibility != 0,
            reachable: true,
        }));
    }

    None
}

pub fn query_single_server(address: &str) -> Option<ServerEntry> {
    let socket = UdpSocket::bind("0.0.0.0:0").ok()?;
    socket
        .set_read_timeout(Some(Duration::from_millis(650)))
        .ok()?;

    let start = Instant::now();
    socket.send_to(A2S_INFO_REQUEST, address).ok()?;

    let mut buf = [0u8; 2048];
    let (len, src) = socket.recv_from(&mut buf).ok()?;
    let elapsed = start.elapsed().as_millis() as u32;

    match parse_a2s_packet(&buf[..len], src, elapsed, false)? {
        PacketKind::Info(entry) => Some(entry),
        PacketKind::Challenge(challenge) => {
            let mut req = Vec::with_capacity(A2S_INFO_REQUEST.len() + 4);
            req.extend_from_slice(A2S_INFO_REQUEST);
            req.extend_from_slice(&challenge);

            let retry_start = Instant::now();
            socket.send_to(&req, src).ok()?;
            let (len2, src2) = socket.recv_from(&mut buf).ok()?;
            let elapsed2 = retry_start.elapsed().as_millis() as u32;

            match parse_a2s_packet(&buf[..len2], src2, elapsed2, false)? {
                PacketKind::Info(entry) => Some(entry),
                PacketKind::Challenge(_) => None,
            }
        }
    }
}

pub fn discover_lan_servers() -> Vec<ServerEntry> {
    let Ok(socket) = UdpSocket::bind("0.0.0.0:0") else {
        return Vec::new();
    };
    if socket.set_broadcast(true).is_err() {
        return Vec::new();
    }
    let _ = socket.set_read_timeout(Some(Duration::from_millis(450)));

    let start = Instant::now();
    for port in [27015u16, 27016, 27017] {
        let broadcast_addr = format!("255.255.255.255:{port}");
        let _ = socket.send_to(A2S_INFO_REQUEST, &broadcast_addr);
        let local_addr = format!("127.0.0.1:{port}");
        let _ = socket.send_to(A2S_INFO_REQUEST, &local_addr);
    }

    let mut results: HashMap<String, ServerEntry> = HashMap::new();
    let mut buf = [0u8; 2048];
    let deadline = Instant::now() + Duration::from_millis(900);

    while Instant::now() < deadline {
        match socket.recv_from(&mut buf) {
            Ok((len, src)) => {
                let ping_ms = start.elapsed().as_millis() as u32;
                match parse_a2s_packet(&buf[..len], src, ping_ms, true) {
                    Some(PacketKind::Info(entry)) => {
                        results.insert(entry.address.clone(), entry);
                    }
                    Some(PacketKind::Challenge(challenge)) => {
                        let mut req = Vec::with_capacity(A2S_INFO_REQUEST.len() + 4);
                        req.extend_from_slice(A2S_INFO_REQUEST);
                        req.extend_from_slice(&challenge);
                        let _ = socket.send_to(&req, src);
                    }
                    None => {}
                }
            }
            Err(e) if e.kind() == std::io::ErrorKind::ConnectionReset || e.raw_os_error() == Some(10054) => continue,
            Err(_) => break,
        }
    }

    let mut servers: Vec<ServerEntry> = results.into_values().collect();
    servers.sort_by(|a, b| a.name.to_ascii_lowercase().cmp(&b.name.to_ascii_lowercase()));
    servers
}

pub fn refresh_all(favorites: &[FavoriteServer]) -> Vec<ServerEntry> {
    let mut map: HashMap<String, ServerEntry> = HashMap::new();

    for entry in discover_lan_servers() {
        map.insert(entry.address.clone(), entry);
    }

    for fav in favorites {
        let addr = fav.address.trim();
        if addr.is_empty() {
            continue;
        }
        if let Some(mut entry) = query_single_server(addr) {
            entry.is_favorite = true;
            if let Some(existing) = map.get(addr) {
                entry.is_lan = existing.is_lan;
            }
            map.insert(addr.to_string(), entry);
        } else if let Some(existing) = map.get_mut(addr) {
            existing.is_favorite = true;
        } else {
            map.insert(
                addr.to_string(),
                ServerEntry {
                    address: addr.to_string(),
                    name: if fav.name.trim().is_empty() {
                        addr.to_string()
                    } else {
                        fav.name.clone()
                    },
                    map: "-".to_string(),
                    game: "-".to_string(),
                    players: 0,
                    max_players: 0,
                    ping_ms: None,
                    is_lan: false,
                    is_favorite: true,
                    password_protected: false,
                    reachable: false,
                },
            );
        }
    }

    let mut list: Vec<ServerEntry> = map.into_values().collect();
    list.sort_by(|a, b| {
        b.is_favorite
            .cmp(&a.is_favorite)
            .then_with(|| b.reachable.cmp(&a.reachable))
            .then_with(|| a.name.to_ascii_lowercase().cmp(&b.name.to_ascii_lowercase()))
    });
    list
}
