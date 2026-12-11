//! Draws a SWF's first frames to PNG files through the C API: render_frames <file.swf> <out dir> [frames] [w h]
//! Software rendering (WARP); RF_GPU=1 draws with the graphics card.
use std::ffi::{CStr, CString, c_char};

extern "C" fn print_log(line: *const c_char) {
    println!("ruffle: {}", unsafe { CStr::from_ptr(line) }.to_string_lossy());
}

extern "C" fn print_fs_command(_user: *mut std::ffi::c_void, command: *const c_char, args: *const c_char) {
    let text = |p: *const c_char| unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned();
    println!("fscommand: {} {}", text(command), text(args));
}

/// RF_TRACE=<filter> (e.g. "warn" or "ruffle_core=debug") prints Ruffle's own log.
/// RF_SCALE=<ScaleMode> and RF_ALIGN=<SAlign> as the ActiveX would set them; RF_SET="name=value|..." variables
/// set after the first frame, as a host's SetVariable; RF_GET="name|..." variables printed at the end.
fn main() {
    let args: Vec<String> = std::env::args().collect();
    let swf = std::fs::read(&args[1]).expect("read swf");
    let out = std::path::Path::new(&args[2]);
    std::fs::create_dir_all(out).unwrap();
    let frames: u32 = args.get(3).and_then(|s| s.parse().ok()).unwrap_or(10);
    let (w, h): (u32, u32) = match (args.get(4), args.get(5)) {
        (Some(w), Some(h)) => (w.parse().unwrap(), h.parse().unwrap()),
        _ => (400, 300),
    };
    ruffle_flash::rf_set_log(Some(print_log));
    if let Ok(filter) = std::env::var("RF_TRACE") {
        tracing_subscriber::fmt().with_env_filter(tracing_subscriber::EnvFilter::new(filter)).init();
    }
    ruffle_flash::rf_use_gpu((std::env::var("RF_GPU").as_deref() == Ok("1")) as i32);
    let url = CString::new(format!("file:///{}", args[1].replace('\\', "/"))).unwrap();
    let flash = ruffle_flash::rf_new(swf.as_ptr(), swf.len(), url.as_ptr(), w, h, 1, Some(print_fs_command), std::ptr::null_mut());
    assert!(!flash.is_null(), "rf_new failed");
    if let Ok(mode) = std::env::var("RF_SCALE") {
        ruffle_flash::rf_set_scale_mode(flash, mode.parse().unwrap_or(0));
    }
    if let Ok(align) = std::env::var("RF_ALIGN") {
        ruffle_flash::rf_set_align(flash, CString::new(align).unwrap().as_ptr());
    }
    let (mut mw, mut mh, mut fps) = (0.0, 0.0, 0.0);
    ruffle_flash::rf_movie_info(flash, &mut mw, &mut mh, &mut fps);
    println!("movie {mw}x{mh} at {fps} fps");
    let mut buf = vec![0u8; (w * h * 4) as usize];
    for i in 0..frames {
        ruffle_flash::rf_tick(flash, 1000.0 / fps.max(1.0));
        if i == 0 {
            for pair in std::env::var("RF_SET").unwrap_or_default().split('|').filter(|p| p.contains('=')) {
                let (name, value) = pair.split_once('=').unwrap();
                let (name, value) = (CString::new(name).unwrap(), CString::new(value).unwrap());
                ruffle_flash::rf_set_variable(flash, name.as_ptr(), value.as_ptr());
            }
        }
        if ruffle_flash::rf_render(flash, buf.as_mut_ptr(), (w * 4) as usize) == 1 {
            let mut rgba = buf.clone();
            for p in rgba.chunks_mut(4) {
                p.swap(0, 2);
            }
            image::save_buffer(out.join(format!("frame_{i:04}.png")), &rgba, w, h, image::ColorType::Rgba8).unwrap();
        }
    }
    for name in std::env::var("RF_GET").unwrap_or_default().split('|').filter(|n| !n.is_empty()) {
        let mut out = vec![0u8; 4096];
        let cname = CString::new(name).unwrap();
        let n = ruffle_flash::rf_get_variable(flash, cname.as_ptr(), out.as_mut_ptr() as *mut c_char, out.len());
        let text = if n < 0 { "(none)".to_string() } else { String::from_utf8_lossy(&out[..n as usize]).into_owned() };
        println!("get {name} = {text}");
    }
    ruffle_flash::rf_free(flash);
    println!("done");
}
