//! Lists a SWF's ActionScript 1/2 (main timeline frames, sprites' frames, init actions, clip events) as AVM1
//! actions, with each action's byte offset in its block: avm1_dump <file.swf> > out.txt
use swf::avm1::read::Reader;
use swf::{Tag, read};

fn dump(place: &str, code: &[u8]) {
    println!("== {place} ({} bytes)", code.len());
    let mut pool = Vec::new();
    actions(code, &mut pool, 1);
}

/// one block of actions; function bodies indented below their definition, with the constant pool in force
fn actions(code: &[u8], pool: &mut Vec<String>, depth: usize) {
    use swf::avm1::types::{Action, Value};
    let pad = "  ".repeat(depth);
    let text = |s: &swf::SwfStr| format!("{:?}", s.to_string_lossy(swf::UTF_8));
    let mut r = Reader::new(code);
    while !r.get_ref().is_empty() {
        let offset = code.len() - r.get_ref().len();
        let action = match r.read_action() {
            Ok(a) => a,
            Err(e) => {
                println!("{pad}{offset:6}  end ({e:?})");
                return;
            }
        };
        match action {
            Action::ConstantPool(strings) => {
                *pool = strings.filter_map(|s| s.ok()).map(|s| s.to_string_lossy(swf::UTF_8)).collect();
                println!("{pad}{offset:6}  ConstantPool {} strings", pool.len());
            }
            Action::Push(values) => {
                let list: Vec<String> = values
                    .filter_map(|v| v.ok())
                    .map(|v| match v {
                        Value::Str(s) => text(s),
                        Value::ConstantPool(i) => format!("{:?}", pool.get(i as usize).cloned().unwrap_or_default()),
                        Value::Register(n) => format!("r{n}"),
                        other => format!("{other:?}"),
                    })
                    .collect();
                println!("{pad}{offset:6}  Push {}", list.join(", "));
            }
            Action::DefineFunction(f) => {
                let params: Vec<String> = f.params.iter().map(|p| p.to_string_lossy(swf::UTF_8)).collect();
                println!("{pad}{offset:6}  function {}({})", text(f.name), params.join(", "));
                actions(f.actions, pool, depth + 1);
            }
            Action::DefineFunction2(f) => {
                let params: Vec<String> = f
                    .params
                    .iter()
                    .map(|p| format!("{}{}", p.name.to_string_lossy(swf::UTF_8), p.register_index.map(|r| format!("=r{r}")).unwrap_or_default()))
                    .collect();
                println!("{pad}{offset:6}  function2 {}({}) regs {} {:?}", text(f.name), params.join(", "), f.register_count, f.flags);
                actions(f.actions, pool, depth + 1);
            }
            Action::If(i) => println!("{pad}{offset:6}  If -> {}", offset as isize + 5 + i.offset as isize),
            Action::Jump(j) => println!("{pad}{offset:6}  Jump -> {}", offset as isize + 5 + j.offset as isize),
            other => println!("{pad}{offset:6}  {other:?}"),
        }
    }
}

fn walk(tags: &[Tag], owner: &str) {
    let mut frame = 1;
    for tag in tags {
        match tag {
            Tag::ShowFrame => frame += 1,
            Tag::DoAction(code) => dump(&format!("{owner} frame {frame}"), code),
            Tag::DoInitAction { id, action_data } => dump(&format!("init action of sprite {id}"), action_data),
            Tag::DefineSprite(sprite) => walk(&sprite.tags, &format!("sprite {}", sprite.id)),
            Tag::PlaceObject(place) => {
                if let Some(actions) = &place.clip_actions {
                    for a in &actions.records {
                        let name = place.name.map(|n| n.to_string_lossy(swf::UTF_8)).unwrap_or_default();
                        dump(&format!("{owner} frame {frame} clip {name:?} depth {} events {:?}", place.depth, a.events), a.action_data);
                    }
                }
            }
            Tag::ExportAssets(assets) => {
                for a in assets {
                    println!("== export {} as {:?}", a.id, a.name.to_string_lossy(swf::UTF_8));
                }
            }
            _ => {}
        }
    }
}

fn main() {
    let path = std::env::args().nth(1).expect("avm1_dump <file.swf>");
    let data = std::fs::read(path).expect("read");
    let buf = read::decompress_swf(&data[..]).expect("not a SWF");
    let swf = read::parse_swf(&buf).expect("parse");
    walk(&swf.tags, "main");
}
