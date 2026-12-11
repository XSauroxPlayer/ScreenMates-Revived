//! Ruffle behind a small C API: the engine of our Flash Player ActiveX stand-in (wrapper/src/flash.c).
//!
//! One `Flash` per Flash control. The host advances it with `rf_tick`, draws it with `rf_render` into a 32-bit
//! top-down BGRA buffer (premultiplied alpha, as UpdateLayeredWindow and AlphaBlend want it) and feeds it mouse
//! events in movie pixels. FSCommands come back through a callback. Rendering is offscreen (wgpu), one device
//! for the whole process.

use std::ffi::{CStr, CString, c_char, c_void};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex, OnceLock};

mod warp;

use ruffle_core::events::{MouseButton, PlayerEvent};
use ruffle_core::external::FsCommandProvider;
use ruffle_core::tag_utils::SwfMovieData;
use ruffle_core::LoadBehavior;
use ruffle_core::{FloatDuration, Player, PlayerBuilder, StageAlign, StageScaleMode};
use ruffle_render_wgpu::backend::{WgpuRenderBackend, create_wgpu_instance, request_adapter_and_device};
use ruffle_render_wgpu::descriptors::Descriptors;
use ruffle_render_wgpu::target::TextureTarget;
use ruffle_render_wgpu::wgpu;

pub type FsCommandFn = extern "C" fn(user: *mut c_void, command: *const c_char, args: *const c_char);
pub type LogFn = extern "C" fn(line: *const c_char);

static LOG: AtomicUsize = AtomicUsize::new(0);
static USE_GPU: AtomicUsize = AtomicUsize::new(0);

fn log(line: &str) {
    let f = LOG.load(Ordering::Relaxed);
    if f != 0 {
        let f: LogFn = unsafe { std::mem::transmute(f) };
        let line = CString::new(line.replace('\0', " ")).unwrap_or_default();
        f(line.as_ptr());
    }
}

/// Where our messages go (the host's log): the graphics adapter, and panics, which would else vanish.
#[unsafe(no_mangle)]
pub extern "C" fn rf_set_log(callback: Option<LogFn>) {
    LOG.store(callback.map_or(0, |f| f as usize), Ordering::Relaxed);
    std::panic::set_hook(Box::new(|info| log(&format!("panic: {info}"))));
}

/// The movie's trace() and Ruffle's warnings about it, to the host's log (it keeps traces for its debug level).
struct Log;

impl ruffle_core::backend::log::LogBackend for Log {
    fn avm_trace(&self, message: &str) {
        log(&format!("trace: {message}"));
    }

    fn avm_warning(&self, message: &str) {
        log(&format!("warning: {message}"));
    }
}

pub struct Flash {
    player: Arc<Mutex<Player>>,
    width: u32,
    height: u32,
}

static DESCRIPTORS: OnceLock<Option<Arc<Descriptors>>> = OnceLock::new();

/// 1: draw with the graphics card. 0 (the default): with Windows' software renderer (WARP), which leaves no shader
/// cache of the graphics driver behind in the user's profile. Before the first `rf_new`.
#[unsafe(no_mangle)]
pub extern "C" fn rf_use_gpu(gpu: i32) {
    USE_GPU.store((gpu != 0) as usize, Ordering::Relaxed);
}

/// Inflates zlib data (`src`, `len` bytes) into `dst` (`cap` bytes): the size written, or -1 when the data is not zlib or
/// does not fit. For the AdTools mates, whose packed resources are zlib.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rf_inflate(src: *const u8, len: usize, dst: *mut u8, cap: usize) -> isize {
    if src.is_null() || dst.is_null() {
        return -1;
    }
    let (src, dst) = unsafe { (std::slice::from_raw_parts(src, len), std::slice::from_raw_parts_mut(dst, cap)) };
    let mut z = flate2::Decompress::new(true);
    match z.decompress(src, dst, flate2::FlushDecompress::Finish) {
        Ok(flate2::Status::StreamEnd) => z.total_out() as isize,
        _ => -1,
    }
}

/// WARP (the only adapter left, see warp.rs) through Direct3D 12, with the limits Ruffle asks of any device (render/wgpu request_device, less the
/// profiler's timer features).
async fn software_device(instance: &wgpu::Instance) -> Result<(wgpu::Adapter, wgpu::Device, wgpu::Queue), String> {
    let adapter = instance
        .request_adapter(&wgpu::RequestAdapterOptions {
            power_preference: wgpu::PowerPreference::LowPower,
            compatible_surface: None,
            force_fallback_adapter: true,
            apply_limit_buckets: false,
        })
        .await
        .map_err(|e| e.to_string())?;
    let mut limits = wgpu::Limits::downlevel_webgl2_defaults()
        .using_resolution(adapter.limits())
        .using_alignment(adapter.limits());
    limits.max_uniform_buffer_binding_size = adapter.limits().max_uniform_buffer_binding_size;
    limits.max_inter_stage_shader_variables = adapter.limits().max_inter_stage_shader_variables;
    limits.max_color_attachments = 4;
    let features = (wgpu::Features::TEXTURE_ADAPTER_SPECIFIC_FORMAT_FEATURES
        | wgpu::Features::TEXTURE_COMPRESSION_BC
        | wgpu::Features::FLOAT32_FILTERABLE)
        & adapter.features();
    let (device, queue) = adapter
        .request_device(&wgpu::DeviceDescriptor {
            label: None,
            required_features: features,
            required_limits: limits,
            memory_hints: Default::default(),
            trace: wgpu::Trace::Off,
            experimental_features: wgpu::ExperimentalFeatures::disabled(),
        })
        .await
        .map_err(|e| e.to_string())?;
    Ok((adapter, device, queue))
}

fn descriptors() -> Option<Arc<Descriptors>> {
    DESCRIPTORS
        .get_or_init(|| {
            let gpu = USE_GPU.load(Ordering::Relaxed) != 0;
            if !gpu && let Err(e) = warp::only_warp() {
                log(&format!("software rendering: {e}"));
                return None;
            }
            let backends = if gpu {
                wgpu::Backends::DX12 | wgpu::Backends::VULKAN | wgpu::Backends::GL
            } else {
                wgpu::Backends::DX12
            };
            let instance = create_wgpu_instance(backends, wgpu::BackendOptions::default(), None);
            let result = if gpu {
                futures::executor::block_on(request_adapter_and_device(
                    backends,
                    &instance,
                    None,
                    wgpu::PowerPreference::LowPower,
                ))
                .map_err(|e| e.to_string())
            } else {
                futures::executor::block_on(software_device(&instance))
            };
            let (adapter, device, queue) = match result {
                Ok(found) => found,
                Err(e) => {
                    log(&format!("no graphics device: {e}"));
                    return None;
                }
            };
            let info = adapter.get_info();
            log(&format!("graphics: {} ({:?})", info.name, info.backend));
            Some(Arc::new(Descriptors::new(instance, adapter, device, queue)))
        })
        .clone()
}

struct FsCommands {
    callback: Option<FsCommandFn>,
    user: usize,
}

impl FsCommandProvider for FsCommands {
    fn on_fs_command(&self, command: &str, args: &str) -> bool {
        let Some(cb) = self.callback else { return false };
        let command = std::ffi::CString::new(command).unwrap_or_default();
        let args = std::ffi::CString::new(args).unwrap_or_default();
        cb(self.user as *mut c_void, command.as_ptr(), args.as_ptr());
        true
    }
}

fn c_str<'a>(p: *const c_char) -> &'a str {
    if p.is_null() {
        return "";
    }
    unsafe { CStr::from_ptr(p) }.to_str().unwrap_or("")
}

/// A player for the SWF in `data`; `url` is its address (file:///...), for relative loads. `width` x `height` is
/// the size it is drawn at. Null when the movie is not a SWF or no graphics device is available.
#[unsafe(no_mangle)]
pub extern "C" fn rf_new(
    data: *const u8,
    len: usize,
    url: *const c_char,
    width: u32,
    height: u32,
    transparent: i32,
    fs_command: Option<FsCommandFn>,
    user: *mut c_void,
) -> *mut Flash {
    std::panic::catch_unwind(|| {
        if data.is_null() || width == 0 || height == 0 {
            return std::ptr::null_mut();
        }
        let bytes = unsafe { std::slice::from_raw_parts(data, len) };
        let movie = match SwfMovieData::from_data(bytes, c_str(url).to_string(), None, None) {
            Ok(movie) => movie,
            Err(e) => {
                log(&format!("not a movie: {e}"));
                return std::ptr::null_mut();
            }
        };
        let Some(descriptors) = descriptors() else { return std::ptr::null_mut() };
        let Ok(target) = TextureTarget::new(&descriptors.device, (width, height)) else {
            return std::ptr::null_mut();
        };
        let Ok(renderer) = WgpuRenderBackend::new(descriptors, target) else {
            return std::ptr::null_mut();
        };
        let player = PlayerBuilder::new()
            .with_renderer(renderer)
            .with_movie(movie)
            .with_viewport_dimensions(width, height, 1.0)
            .with_fs_commands(Box::new(FsCommands { callback: fs_command, user: user as usize }))
            .with_log(Log)
            .with_autoplay(true)
            // the whole movie is in memory: preload it at once, so the first frame runs on the first tick, as
            // Flash does with a local file (else a big movie runs its first frame ticks later, after the host has
            // set variables that frame then resets: My Felix's gScreenInfo)
            .with_load_behavior(LoadBehavior::Blocking)
            .build();
        if transparent != 0 {
            let mut p = player.lock().unwrap();
            p.set_window_mode("transparent");
            p.set_background_color(None);
        }
        Box::into_raw(Box::new(Flash { player, width, height }))
    })
    .unwrap_or(std::ptr::null_mut())
}

#[unsafe(no_mangle)]
pub extern "C" fn rf_free(flash: *mut Flash) {
    if !flash.is_null() {
        let _ = std::panic::catch_unwind(|| drop(unsafe { Box::from_raw(flash) }));
    }
}

fn with<R>(flash: *mut Flash, default: R, f: impl FnOnce(&mut Flash) -> R) -> R {
    if flash.is_null() {
        return default;
    }
    let flash = unsafe { &mut *flash };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| f(flash))).unwrap_or(default)
}

/// Advances the movie by `ms` milliseconds (frames run at the movie's own rate).
#[unsafe(no_mangle)]
pub extern "C" fn rf_tick(flash: *mut Flash, ms: f64) {
    with(flash, (), |f| f.player.lock().unwrap().tick(FloatDuration::from_millis(ms)))
}

/// Milliseconds until the movie wants its next frame.
#[unsafe(no_mangle)]
pub extern "C" fn rf_time_to_next_frame(flash: *mut Flash) -> f64 {
    with(flash, 40.0, |f| f.player.lock().unwrap().time_til_next_frame().as_secs_f64() * 1000.0)
}

/// Draws the current frame into `bgra` (width x height pixels, `stride` bytes a row, top-down), premultiplied.
/// Returns 1 when drawn.
#[unsafe(no_mangle)]
pub extern "C" fn rf_render(flash: *mut Flash, bgra: *mut u8, stride: usize) -> i32 {
    with(flash, 0, |f| {
        let image = {
            let mut player = f.player.lock().unwrap();
            player.render();
            let renderer = <dyn std::any::Any>::downcast_mut::<WgpuRenderBackend<TextureTarget>>(
                player.renderer_mut(),
            );
            match renderer.and_then(|r| r.capture_frame()) {
                Some(image) => image,
                None => return 0,
            }
        };
        let (w, h) = (image.width().min(f.width) as usize, image.height().min(f.height) as usize);
        let src = image.as_raw();
        for y in 0..h {
            let row = unsafe { std::slice::from_raw_parts_mut(bgra.add(y * stride), w * 4) };
            for x in 0..w {
                let s = &src[(y * image.width() as usize + x) * 4..][..4];
                // capture_frame gives straight RGBA: premultiply for Windows
                let a = s[3] as u32;
                let pm = |c: u8| ((c as u32 * a + 127) / 255) as u8;
                row[x * 4] = pm(s[2]);
                row[x * 4 + 1] = pm(s[1]);
                row[x * 4 + 2] = pm(s[0]);
                row[x * 4 + 3] = s[3];
            }
        }
        1
    })
}

/// New size, in pixels.
#[unsafe(no_mangle)]
pub extern "C" fn rf_resize(flash: *mut Flash, width: u32, height: u32) {
    if width == 0 || height == 0 {
        return;
    }
    with(flash, (), |f| {
        f.width = width;
        f.height = height;
        f.player
            .lock()
            .unwrap()
            .set_viewport_dimensions(ruffle_core::ViewportDimensions { width, height, scale_factor: 1.0 });
    })
}

/// Mouse: kind 0 move, 1 down, 2 up, 3 leave; button 0 left, 1 right, 2 middle. Returns 1 when the movie used it.
#[unsafe(no_mangle)]
pub extern "C" fn rf_mouse(flash: *mut Flash, kind: i32, x: f64, y: f64, button: i32) -> i32 {
    let button = match button {
        1 => MouseButton::Right,
        2 => MouseButton::Middle,
        _ => MouseButton::Left,
    };
    let event = match kind {
        0 => PlayerEvent::MouseMove { x, y },
        1 => PlayerEvent::MouseDown { x, y, button, index: None },
        2 => PlayerEvent::MouseUp { x, y, button },
        _ => PlayerEvent::MouseLeave,
    };
    with(flash, 0, |f| f.player.lock().unwrap().handle_event(event) as i32)
}

#[unsafe(no_mangle)]
pub extern "C" fn rf_set_playing(flash: *mut Flash, playing: i32) {
    with(flash, (), |f| f.player.lock().unwrap().set_is_playing(playing != 0))
}

#[unsafe(no_mangle)]
pub extern "C" fn rf_is_playing(flash: *mut Flash) -> i32 {
    with(flash, 0, |f| f.player.lock().unwrap().is_playing() as i32)
}

/// ScaleMode of the Flash ActiveX: 0 show all, 1 no border, 2 exact fit, 3 no scale. The movie may still change it.
#[unsafe(no_mangle)]
pub extern "C" fn rf_set_scale_mode(flash: *mut Flash, mode: i32) {
    let mode = match mode {
        1 => StageScaleMode::NoBorder,
        2 => StageScaleMode::ExactFit,
        3 => StageScaleMode::NoScale,
        _ => StageScaleMode::ShowAll,
    };
    with(flash, (), |f| f.player.lock().unwrap().set_scale_mode(mode))
}

/// SAlign of the Flash ActiveX: letters L, T, R, B in any order; none centres the movie.
#[unsafe(no_mangle)]
pub extern "C" fn rf_set_align(flash: *mut Flash, align: *const c_char) {
    let mut a = StageAlign::empty();
    for c in c_str(align).chars() {
        match c.to_ascii_uppercase() {
            'L' => a |= StageAlign::LEFT,
            'T' => a |= StageAlign::TOP,
            'R' => a |= StageAlign::RIGHT,
            'B' => a |= StageAlign::BOTTOM,
            _ => {}
        }
    }
    with(flash, (), |f| {
        f.player.lock().unwrap().mutate_with_update_context(|context| context.stage.set_align(context, a))
    })
}

/// SetVariable of the Flash ActiveX (UTF-8 name and value; ActionScript 1/2 movies).
#[unsafe(no_mangle)]
pub extern "C" fn rf_set_variable(flash: *mut Flash, name: *const c_char, value: *const c_char) {
    let (name, value) = (c_str(name), c_str(value));
    with(flash, (), |f| f.player.lock().unwrap().set_variable(name, value))
}

/// GetVariable of the Flash ActiveX: the value as UTF-8 into `out` (`cap` bytes, NUL included), its length, or -1 when
/// the movie has no such variable.
#[unsafe(no_mangle)]
pub extern "C" fn rf_get_variable(flash: *mut Flash, name: *const c_char, out: *mut c_char, cap: usize) -> isize {
    let name = c_str(name);
    with(flash, -1, |f| match f.player.lock().unwrap().get_variable(name) {
        Some(value) if !out.is_null() && cap > 0 => {
            let n = value.len().min(cap - 1);
            unsafe {
                std::ptr::copy_nonoverlapping(value.as_ptr(), out as *mut u8, n);
                *out.add(n) = 0;
            }
            n as isize
        }
        Some(value) => value.len() as isize,
        None => -1,
    })
}

/// The movie's own size in pixels and frame rate.
#[unsafe(no_mangle)]
pub extern "C" fn rf_movie_info(flash: *mut Flash, width: *mut f64, height: *mut f64, fps: *mut f64) {
    with(flash, (), |f| {
        let mut player = f.player.lock().unwrap();
        let (w, h) = player.mutate_with_update_context(|ctx| {
            let m = &ctx.root_swf;
            (m.width().to_pixels(), m.height().to_pixels())
        });
        let rate = player.frame_rate();
        unsafe {
            if !width.is_null() {
                *width = w;
            }
            if !height.is_null() {
                *height = h;
            }
            if !fps.is_null() {
                *fps = rate;
            }
        }
    })
}
