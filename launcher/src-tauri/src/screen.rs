// SPDX-License-Identifier: GPL-3.0-or-later
//! The size of this PC's screen. The first Set up uses it to start on the Low preset (720p) on a small one, such as a handheld's
//! (settings.rs). From fefw-recomp #159 (metrist38), which picks an output size by screen; the Windows probe here asks the display modes
//! (EnumDisplayDevicesW + EnumDisplaySettingsW) instead of running PowerShell. Linux reads /sys/class/drm.
//! No window is needed. With more than one display the largest counts: a handheld docked to a big screen keeps the bigger picture.
//! OBELISK_SCREEN=1280x800 stands in for the probe (tests, or a PC the probe gets wrong).

/// `1280x800` -> (1280, 800); a trailing `i` (an interlaced mode) is ignored.
fn parse_size(s: &str) -> Option<(u32, u32)> {
    let (w, h) = s.trim().trim_end_matches('i').split_once('x')?;
    let (w, h) = (w.parse().ok()?, h.parse().ok()?);
    (w > 0 && h > 0).then_some((w, h))
}

fn largest_of(sizes: impl IntoIterator<Item = (u32, u32)>) -> Option<(u32, u32)> {
    sizes.into_iter().max_by_key(|&(w, h)| u64::from(w) * u64::from(h))
}

#[cfg(windows)]
fn probe() -> Vec<(u32, u32)> {
    // DISPLAY_DEVICEW and DEVMODEW as byte blocks: only the fields read here, at their documented offsets.
    #[repr(C)]
    struct DisplayDevice {
        cb: u32,
        device_name: [u16; 32],
        device_string: [u16; 128],
        state_flags: u32,
        device_id: [u16; 128],
        device_key: [u16; 128],
    }
    #[repr(C, align(4))]
    struct DevMode([u8; 220]);
    #[link(name = "user32")]
    extern "system" {
        fn EnumDisplayDevicesW(device: *const u16, index: u32, dd: *mut DisplayDevice, flags: u32) -> i32;
        fn EnumDisplaySettingsW(device: *const u16, mode: u32, dm: *mut DevMode) -> i32;
    }
    const ENUM_CURRENT_SETTINGS: u32 = 0xFFFF_FFFF;
    const DISPLAY_DEVICE_ACTIVE: u32 = 0x1;
    const DM_SIZE_OFFSET: usize = 68;
    const DM_PELS_WIDTH_OFFSET: usize = 172;
    const DM_PELS_HEIGHT_OFFSET: usize = 176;
    let read_u32 = |dm: &DevMode, at: usize| u32::from_le_bytes([dm.0[at], dm.0[at + 1], dm.0[at + 2], dm.0[at + 3]]);
    let mode_of = |name: *const u16| -> Option<(u32, u32)> {
        let mut dm = DevMode([0; 220]);
        dm.0[DM_SIZE_OFFSET..DM_SIZE_OFFSET + 2].copy_from_slice(&220u16.to_le_bytes());
        // SAFETY: dm is a zeroed DEVMODEW-sized block with dmSize set; name is null or a NUL-terminated device name.
        if unsafe { EnumDisplaySettingsW(name, ENUM_CURRENT_SETTINGS, &mut dm) } == 0 {
            return None;
        }
        let (w, h) = (read_u32(&dm, DM_PELS_WIDTH_OFFSET), read_u32(&dm, DM_PELS_HEIGHT_OFFSET));
        (w > 0 && h > 0).then_some((w, h))
    };
    let mut out = Vec::new();
    for i in 0..16u32 {
        // SAFETY: DisplayDevice matches DISPLAY_DEVICEW's layout, cb set to its size.
        let mut dd: DisplayDevice = unsafe { std::mem::zeroed() };
        dd.cb = std::mem::size_of::<DisplayDevice>() as u32;
        if unsafe { EnumDisplayDevicesW(std::ptr::null(), i, &mut dd, 0) } == 0 {
            break;
        }
        if dd.state_flags & DISPLAY_DEVICE_ACTIVE == 0 {
            continue;
        }
        if let Some(s) = mode_of(dd.device_name.as_ptr()) {
            out.push(s);
        }
    }
    if out.is_empty() {
        out.extend(mode_of(std::ptr::null())); // the primary display
    }
    out
}

#[cfg(not(windows))]
fn probe() -> Vec<(u32, u32)> {
    let Ok(dir) = std::fs::read_dir("/sys/class/drm") else { return Vec::new() };
    let read = |p: std::path::PathBuf| std::fs::read_to_string(p).unwrap_or_default();
    dir.flatten()
        .filter(|d| read(d.path().join("status")).trim() == "connected")
        .filter_map(|d| read(d.path().join("modes")).lines().next().and_then(parse_size))
        .collect()
}

/// The largest screen found, None when nothing says.
pub fn size() -> Option<(u32, u32)> {
    match std::env::var("OBELISK_SCREEN") {
        Ok(v) if !v.trim().is_empty() => parse_size(&v),
        _ => largest_of(probe()),
    }
}

/// Whether a first ObeliskChamber.ini gets the Low preset: a known screen smaller than 1920x1080, such as a Steam Deck's. The sides are
/// compared long to long, since a handheld's panel may report itself upright (the Deck's is 800x1280).
pub fn is_small(screen: Option<(u32, u32)>) -> bool {
    screen.is_some_and(|(w, h)| w.max(h) < 1920 || w.min(h) < 1080)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sizes() {
        assert_eq!(parse_size("800x1280\n"), Some((800, 1280)));
        assert_eq!(parse_size("1920x1080i"), Some((1920, 1080)));
        assert_eq!(parse_size("x"), None, "an adapter with no screen");
        assert_eq!(parse_size("0x0"), None);
        assert_eq!(largest_of([(800, 1280), (3840, 2160)]), Some((3840, 2160)));
        assert_eq!(largest_of([]), None);
    }

    #[test]
    fn small_screens() {
        for s in [(800, 1280), (1280, 800), (1366, 768), (1600, 900)] {
            assert!(is_small(Some(s)), "{s:?}");
        }
        for s in [(1920, 1080), (1200, 1920), (2560, 1080), (2256, 1504), (2560, 1440), (3840, 2160)] {
            assert!(!is_small(Some(s)), "{s:?}");
        }
        assert!(!is_small(None));
    }

    #[cfg(windows)]
    #[test]
    fn this_pc_has_a_screen_size() {
        // the probe answers on a desktop session (a CI runner without a display may not: then nothing to check)
        for (w, h) in probe() {
            assert!(w > 0 && h > 0);
        }
    }
}
