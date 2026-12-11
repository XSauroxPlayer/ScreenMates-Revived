//! Software rendering without the graphics card's driver.
//!
//! wgpu picks WARP (Windows' software renderer) only after it has made a device on every adapter, which loads the
//! graphics card's driver, and the driver then updates its shader cache in the user's profile. So, in this process
//! and only when the host asked for software rendering, DXGI's adapter list is WARP alone: `EnumAdapters1` of the
//! DXGI factory (one vtable for every factory of the process) gives WARP at index 0 and nothing after.

use std::ffi::c_void;
use std::sync::Once;

use windows::Win32::Foundation::E_POINTER;
use windows::Win32::Graphics::Dxgi::{
    CreateDXGIFactory1, DXGI_ERROR_NOT_FOUND, IDXGIAdapter1, IDXGIFactory1, IDXGIFactory1_Vtbl, IDXGIFactory4,
};
use windows::Win32::System::Memory::{PAGE_PROTECTION_FLAGS, PAGE_READWRITE, VirtualProtect};
use windows::core::{HRESULT, Interface};

unsafe extern "system" fn enum_adapters1(this: *mut c_void, index: u32, out: *mut *mut c_void) -> HRESULT {
    if out.is_null() {
        return E_POINTER;
    }
    unsafe { *out = std::ptr::null_mut() };
    if index > 0 {
        return DXGI_ERROR_NOT_FOUND;
    }
    let Some(factory) = (unsafe { IDXGIFactory1::from_raw_borrowed(&this) }) else { return E_POINTER };
    match factory.cast::<IDXGIFactory4>().and_then(|f| unsafe { f.EnumWarpAdapter::<IDXGIAdapter1>() }) {
        Ok(adapter) => {
            unsafe { *out = adapter.into_raw() };
            HRESULT(0)
        }
        Err(e) => e.code(),
    }
}

/// Makes WARP the only adapter DXGI lists in this process. Before wgpu makes its instance; once.
pub fn only_warp() -> Result<(), String> {
    static DONE: Once = Once::new();
    let mut result = Ok(());
    DONE.call_once(|| {
        result = (|| {
            let factory: IDXGIFactory1 = unsafe { CreateDXGIFactory1() }.map_err(|e| e.to_string())?;
            let vtable = unsafe { *(factory.as_raw() as *const *mut IDXGIFactory1_Vtbl) };
            let slot = unsafe { &raw mut (*vtable).EnumAdapters1 };
            let mut old = PAGE_PROTECTION_FLAGS(0);
            let size = std::mem::size_of_val(unsafe { &*slot });
            unsafe { VirtualProtect(slot as *const c_void, size, PAGE_READWRITE, &mut old) }
                .map_err(|e| e.to_string())?;
            unsafe { slot.write(enum_adapters1) };
            unsafe { VirtualProtect(slot as *const c_void, size, old, &mut old) }.map_err(|e| e.to_string())?;
            Ok(())
        })();
    });
    result
}
