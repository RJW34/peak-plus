// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// Interop between our C chat member (chat_peer.exe, online/chat) and Brawl Online's Rust side:
// mmclient's chat member (`mmclient::chat::ChatSession`, RustCrypto) as the other players, and
// mm's own request parser (`common::chat::ChatRequest::parse`) for everything ours sends. This
// program plays mm: it keeps the group, re-sends `chat-group` after each `chat-key`, and turns each
// `chat-send` box into a `chat-msg`. run_interop.cmd builds it against upstream/brawlonline.net.
//   interop <chat_peer.exe>

use std::io::{BufRead, BufReader, Write};
use std::process::{Child, ChildStdin, ChildStdout, Command, Stdio};
use std::sync::atomic::{AtomicU32, Ordering};

use common::chat::ChatRequest;
use mmclient::chat::{ChatSession, Identity};
use serde_json::{json, Value};

const WII: &str = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
const BOB: &str = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
const CAROL: &str = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";

static CHECKS: AtomicU32 = AtomicU32::new(0);
static FAILURES: AtomicU32 = AtomicU32::new(0);

fn check(ok: bool, what: &str) {
    CHECKS.fetch_add(1, Ordering::Relaxed);
    if !ok {
        FAILURES.fetch_add(1, Ordering::Relaxed);
        println!("  FAIL {what}");
    }
}

/// chat_peer.exe: one command in, its lines out until DONE.
struct Wii {
    _child: Child,
    stdin: ChildStdin,
    stdout: BufReader<ChildStdout>,
}

#[derive(Default)]
struct Reply {
    out: Vec<Value>,
    lines: Vec<(u32, String, String)>,
    sent: Option<i32>,
    key: Option<String>,
}

impl Wii {
    fn start(exe: &str) -> Wii {
        let mut child = Command::new(exe).stdin(Stdio::piped()).stdout(Stdio::piped()).spawn().expect("chat_peer");
        let stdin = child.stdin.take().unwrap();
        let stdout = BufReader::new(child.stdout.take().unwrap());
        Wii { _child: child, stdin, stdout }
    }

    fn cmd(&mut self, line: &str) -> Reply {
        writeln!(self.stdin, "{line}").unwrap();
        self.stdin.flush().unwrap();
        let mut r = Reply::default();
        loop {
            let mut s = String::new();
            if self.stdout.read_line(&mut s).unwrap() == 0 {
                panic!("chat_peer ended");
            }
            let s = s.trim_end_matches(['\r', '\n']);
            if s == "DONE" {
                return r;
            } else if let Some(j) = s.strip_prefix("OUT ") {
                r.out.push(serde_json::from_str(j).expect("our output is JSON"));
            } else if let Some(l) = s.strip_prefix("LINE ") {
                let (kind, rest) = l.split_once(' ').unwrap();
                let (name, text) = rest.split_once('\t').unwrap();
                r.lines.push((kind.parse().unwrap(), name.into(), text.into()));
            } else if let Some(n) = s.strip_prefix("SENT ") {
                r.sent = Some(n.parse().unwrap());
            } else if let Some(k) = s.strip_prefix("KEY ") {
                r.key = Some(k.into());
            }
        }
    }

    fn mm(&mut self, v: &Value) -> Reply {
        self.cmd(&format!("MM {v}"))
    }
}

struct Member {
    uid: &'static str,
    name: &'static str,
    id_key: String,
    kx: Option<String>,
    sig: Option<String>,
}

/// mm, for one group: our Wii and mmclient sessions.
struct Mm {
    group: String,
    kind: &'static str,
    members: Vec<Member>,
    wii: Wii,
    rust: Vec<(&'static str, ChatSession)>,
    /// Everything shown on the Wii, and every event of the Rust members.
    wii_lines: Vec<(u32, String, String)>,
    rust_events: Vec<(&'static str, Value)>,
    /// What ours sent, as mm's parser read it.
    parsed: Vec<ChatRequest>,
}

impl Mm {
    fn group_json(&self, you: &str) -> Value {
        let members: Vec<Value> = self
            .members
            .iter()
            .map(|m| {
                json!({"uid": m.uid, "displayName": m.name, "connectCode": format!("{}#1", m.name.to_uppercase()),
                       "idKey": m.id_key, "kx": m.kx, "kxSig": m.sig})
            })
            .collect();
        json!({"type": "chat-group", "group": self.group, "kind": self.kind, "you": you, "members": members})
    }

    fn broadcast(&mut self) {
        let g = self.group_json(WII);
        let r = self.wii.mm(&g);
        self.from_wii(r);
        for i in 0..self.rust.len() {
            let g = self.group_json(self.rust[i].0);
            let (events, requests) = self.rust[i].1.on_message(&g);
            let uid = self.rust[i].0;
            self.rust_events.extend(events.into_iter().map(|e| (uid, e)));
            for q in requests {
                self.request(uid, &q);
            }
        }
    }

    fn from_wii(&mut self, r: Reply) {
        self.wii_lines.extend(r.lines);
        for v in r.out {
            let kind = v["type"].as_str().unwrap_or("").to_string();
            match ChatRequest::parse(&kind, &v) {
                Ok(req) => self.parsed.push(req),
                Err(e) => check(false, &format!("mm refuses our {v}: {e}")),
            }
            self.request(WII, &v);
        }
    }

    /// A request as mm handles it.
    fn request(&mut self, from: &str, v: &Value) {
        let kind = v["type"].as_str().unwrap_or("");
        let req = ChatRequest::parse(kind, v).expect("a request mm accepts");
        match req {
            ChatRequest::Key { group, kx, sig } => {
                check(group == self.group, "chat-key for the group");
                let m = self.members.iter_mut().find(|m| m.uid == from).unwrap();
                m.kx = Some(hex::encode(kx));
                m.sig = Some(hex::encode(sig));
                self.broadcast();
            }
            ChatRequest::Send { group, boxes } => {
                check(group == self.group, "chat-send for the group");
                for (to, sealed) in boxes {
                    let msg = json!({"type": "chat-msg", "group": group, "from": from, "box": hex::encode(sealed)});
                    if to == WII {
                        let r = self.wii.mm(&msg);
                        self.from_wii(r);
                    } else if let Some(i) = self.rust.iter().position(|(u, _)| *u == to) {
                        let (events, _) = self.rust[i].1.on_message(&msg);
                        self.rust_events.extend(events.into_iter().map(|e| (self.rust[i].0, e)));
                    } else {
                        check(false, "a box for someone outside the group");
                    }
                }
            }
            _ => {}
        }
    }

    fn rust_say(&mut self, i: usize, text: &str) {
        let (req, _) = self.rust[i].1.compose(text).expect("compose");
        let uid = self.rust[i].0;
        self.request(uid, &req);
    }

    fn wii_say(&mut self, text: &str) -> i32 {
        let r = self.wii.cmd(&format!("SEND {text}"));
        let sent = r.sent.unwrap();
        self.from_wii(r);
        sent
    }

    /// What mmclient member `uid` read from our Wii.
    fn rust_texts(&self, uid: &str) -> Vec<String> {
        self.rust_events
            .iter()
            .filter(|(u, e)| *u == uid && e["type"] == "mmclient-chat-msg" && e["from"] == WII)
            .map(|(_, e)| e["text"].as_str().unwrap().to_string())
            .collect()
    }
}

fn setup(exe: &str, group: &str, kind: &'static str, rust_members: &[(&'static str, &'static str, u8)]) -> Mm {
    let mut wii = Wii::start(exe);
    let r = wii.cmd(&format!("INIT {WII} {} {}", "11".repeat(32), "22".repeat(32)));
    let wii_key = r.key.unwrap();
    check(wii_key == hex::encode(Identity::from_seed([0x11; 32]).public()), "our chatKey is mmclient's for the same seed");
    let mut members = vec![Member { uid: WII, name: "wii", id_key: wii_key, kx: None, sig: None }];
    let mut rust = vec![];
    for &(uid, name, seed) in rust_members {
        let id = Identity::from_seed([seed; 32]);
        members.push(Member { uid, name, id_key: id.public_hex(), kx: None, sig: None });
        rust.push((uid, ChatSession::new(id)));
    }
    Mm {
        group: group.into(),
        kind,
        members,
        wii,
        rust,
        wii_lines: vec![],
        rust_events: vec![],
        parsed: vec![],
    }
}

fn main() {
    let exe = std::env::args().nth(1).expect("usage: interop <chat_peer.exe>");

    println!("== a room: our Wii and two mmclient members");
    let mut mm = setup(&exe, "room-KFQB-12", "room", &[(BOB, "bob", 2), (CAROL, "carol", 3)]);
    mm.broadcast();
    let keys = mm.parsed.iter().filter(|r| matches!(r, ChatRequest::Key { .. })).count();
    check(keys == 1, "our Wii sends one chat-key mm accepts");
    for (uid, s) in &mm.rust {
        check(s.readers().contains(&WII.to_string()), &format!("{uid} verified our group key"));
    }
    check(mm.wii_say("  gg   ｗｐ ねこ\u{202E} ") == 0, "our send");
    for uid in [BOB, CAROL] {
        check(mm.rust_texts(uid) == vec!["gg ｗｐ ねこ"], &format!("{uid} read our line"));
    }
    mm.rust_say(0, "one more?");
    mm.rust_say(1, "sure \u{1F600}");
    let shown: Vec<_> = mm.wii_lines.iter().filter(|l| l.0 == 0).map(|l| (l.1.clone(), l.2.clone())).collect();
    check(
        shown == vec![("bob".into(), "one more?".into()), ("carol".into(), "sure \u{1F600}".into())],
        &format!("our Wii read theirs: {shown:?}"),
    );
    // 20 more: ours stops at its limit (5 in 5 s; chat_peer's clock moves 100 ms a command).
    let mut refused = 0;
    for i in 0..20 {
        refused += (mm.wii_say(&format!("line {i}")) == 4) as u32;
    }
    check(refused == 16, &format!("too fast after 5 in 5 s ({refused} refused)"));
    let sends = mm.parsed.iter().filter(|r| matches!(r, ChatRequest::Send { .. })).count();
    let drops = mm.rust_events.iter().filter(|(_, e)| e["type"] == "mmclient-chat-drop").count();
    check(drops == 0, "mmclient dropped nothing of ours");
    check(mm.rust_texts(BOB).len() == sends, "each send reached bob");
    println!("   {} requests from ours accepted by mm's parser ({} chat-send); bob read {}, carol {}",
             mm.parsed.len(), sends, mm.rust_texts(BOB).len(), mm.rust_texts(CAROL).len());

    println!("== a match group: the connection drops, chat-rejoin");
    let mut mm = setup(&exe, "mode.unranked-2026-10-21T14:42:55.233Z-4cd", "match", &[(BOB, "bob", 2)]);
    mm.broadcast();
    mm.rust_say(0, "glhf");
    let r = mm.wii.cmd("LOST");
    mm.from_wii(r);
    let rejoin = mm.parsed.iter().find_map(|r| match r {
        ChatRequest::Rejoin { group, members } => Some((group.clone(), members.clone())),
        _ => None,
    });
    check(
        rejoin == Some((mm.group.clone(), vec![WII.to_string(), BOB.to_string()])),
        &format!("chat-rejoin as mm parses it: {rejoin:?}"),
    );
    // mm takes it back: the group again, our key not yet known to the new mm.
    for m in mm.members.iter_mut().filter(|m| m.uid == WII) {
        m.kx = None;
        m.sig = None;
    }
    mm.broadcast();
    check(mm.wii_lines.iter().any(|l| l.2 == "Reconnected."), "Reconnected.");
    check(mm.wii_say("gg") == 0, "send after the rejoin");
    check(mm.rust_texts(BOB) == vec!["gg"], "bob read it");
    let r = mm.wii.cmd("LEAVE");
    mm.from_wii(r);
    check(matches!(mm.parsed.last(), Some(ChatRequest::Leave { .. })), "chat-leave as mm parses it");
    println!("   {} requests from ours accepted by mm's parser", mm.parsed.len());

    let (checks, failures) = (CHECKS.load(Ordering::Relaxed), FAILURES.load(Ordering::Relaxed));
    println!("{checks} checks, {failures} failed");
    std::process::exit(if failures == 0 { 0 } else { 1 });
}
