//! Each supported update of the game keeps its own saves, save backups and mods: the newest update (1.2.0) uses the plain folders
//! (`save`, `save-backups`, `mods`), an older one the folder with its version after it (`save-131072`, `save-backups-131072`,
//! `mods-131072`). The newest update's folder holds the marker file `game_version.txt`.
//!
//! The layout before (releases up to 0.4.x, and the PR 414 test builds) was the other way round: the plain folder held 131072's
//! files and 1.2.0 had `-1.2.0` folders. A plain folder without the marker is from that layout, and `flip` changes it once: it
//! becomes the `-131072` folder and the `-1.2.0` folder (if any) becomes the plain one. The game does the same for its save folder
//! at start (game-build/fefw/src/fefw_main.cpp flip_layout), for players who start ObeliskChamber.exe without this launcher;
//! Set up reads the version's mods folder (game-build/release/fefw_build.py mods_dir).

use std::fs;
use std::path::{Path, PathBuf};

/// In the newest update's folders (fefw_main.cpp kLayoutMarker).
pub const MARKER: &str = "game_version.txt";
const NEWEST: &str = "1.2.0";
const OLD_SUFFIX: &str = "-131072";
/// PR 414's name for 1.2.0's folders.
const TEST_SUFFIX: &str = "-1.2.0";
/// main's build ID of update 131072, the only update older than the newest (fefw_main.cpp kMainBuilds).
const BUILD_131072: &str = "DB93B0125F4850601D61C3EDDE012F8EB2ECFE77";

/// The folder suffix of main's build `build` (upper- or lower-case hex): "-131072" for 131072, "" for the newest update and for an
/// unknown or empty build.
pub fn suffix_of(build: &str) -> &'static str {
    if build.len() >= 40 && build[..40].eq_ignore_ascii_case(BUILD_131072) {
        OLD_SUFFIX
    } else {
        ""
    }
}

/// `base` with `suffix` after its last component (save -> save-131072).
pub fn with_suffix(base: &Path, suffix: &str) -> PathBuf {
    if suffix.is_empty() {
        return base.to_path_buf();
    }
    match base.file_name() {
        Some(n) => base.with_file_name(format!("{}{suffix}", n.to_string_lossy())),
        None => base.to_path_buf(),
    }
}

fn sibling(base: &Path, suffix: &str) -> Option<PathBuf> {
    base.file_name().map(|n| base.with_file_name(format!("{}{suffix}", n.to_string_lossy())))
}

/// A regular file below `d` other than the marker at its top.
fn has_files(d: &Path) -> bool {
    let mut stack = vec![(d.to_path_buf(), true)];
    while let Some((dir, top)) = stack.pop() {
        let Ok(rd) = fs::read_dir(&dir) else { continue };
        for e in rd.flatten() {
            let Ok(ft) = e.file_type() else { continue };
            if ft.is_dir() {
                stack.push((e.path(), false));
            } else if ft.is_file() && !(top && e.file_name() == MARKER) {
                return true;
            }
        }
    }
    false
}

/// Writes the marker into `d` (made when missing).
pub fn mark(d: &Path) -> Result<(), String> {
    fs::create_dir_all(d).map_err(|e| format!("{}: {e}", d.display()))?;
    let m = d.join(MARKER);
    if m.is_file() {
        return Ok(());
    }
    fs::write(&m, format!("{NEWEST}\n")).map_err(|e| format!("{}: {e}", m.display()))
}

/// Changes the folder `base` of the layout before (see the module comment) once. Ok(Some(note)) when it moved something, Ok(None)
/// when there was nothing to do; a folder whose `-131072` sibling already exists is left as it is (an error, nothing moved).
pub fn flip(base: &Path) -> Result<Option<String>, String> {
    if !base.is_dir() || base.join(MARKER).exists() {
        return Ok(None);
    }
    let (Some(old), Some(test)) = (sibling(base, OLD_SUFFIX), sibling(base, TEST_SUFFIX)) else { return Ok(None) };
    let test_there = test.is_dir();
    let mut notes = Vec::new();
    if has_files(base) {
        if old.exists() {
            return Err(format!("{} has no {MARKER} and {} exists too: neither was moved. Move update 131072's files into {} by hand.",
                               base.display(), old.display(), old.display()));
        }
        fs::rename(base, &old).map_err(|e| format!("Moving {} to {} failed: {e}", base.display(), old.display()))?;
        notes.push(format!("{} -> {} (update 131072)", base.display(), old.display()));
    } else if test_there {
        let _ = fs::remove_dir_all(base); // empty but for folders: nothing to keep
    }
    if test_there {
        fs::rename(&test, base).map_err(|e| format!("Moving {} to {} failed: {e}", test.display(), base.display()))?;
        notes.push(format!("{} -> {} (update 1.2.0)", test.display(), base.display()));
    }
    mark(base)?;
    Ok(if notes.is_empty() { None } else { Some(notes.join("; ")) })
}

/// Flips each folder, collecting what moved and what could not be moved (one line each).
pub fn flip_all(bases: &[PathBuf]) -> Vec<String> {
    let mut out = Vec::new();
    for b in bases {
        match flip(b) {
            Ok(Some(n)) => out.push(format!("Moved {n}.")),
            Ok(None) => {}
            Err(e) => out.push(e),
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tmp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("obc_layout_{}_{name}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }
    fn put(p: &Path, text: &str) {
        fs::create_dir_all(p.parent().unwrap()).unwrap();
        fs::write(p, text).unwrap();
    }

    #[test]
    fn suffix_by_build() {
        assert_eq!(suffix_of(BUILD_131072), "-131072");
        assert_eq!(suffix_of(&BUILD_131072.to_lowercase()), "-131072");
        assert_eq!(suffix_of("BDE67CF40E0FE77113188F3AA9D01DD545C6B536"), "");
        assert_eq!(suffix_of(""), "");
        assert_eq!(with_suffix(Path::new("a/save"), "-131072"), PathBuf::from("a/save-131072"));
        assert_eq!(with_suffix(Path::new("a/save"), ""), PathBuf::from("a/save"));
    }

    #[test]
    fn old_layout_with_both_versions() {
        let d = tmp("both");
        put(&d.join("save/account/a.meta"), "131072");
        put(&d.join("save-1.2.0/account/a.meta"), "1.2.0");
        assert!(flip(&d.join("save")).unwrap().is_some());
        assert_eq!(fs::read_to_string(d.join("save-131072/account/a.meta")).unwrap(), "131072");
        assert_eq!(fs::read_to_string(d.join("save/account/a.meta")).unwrap(), "1.2.0");
        assert!(d.join("save").join(MARKER).is_file());
        assert!(!d.join("save-1.2.0").exists());
        assert_eq!(flip(&d.join("save")).unwrap(), None); // once only
        let _ = fs::remove_dir_all(&d);
    }

    #[test]
    fn old_layout_131072_only() {
        let d = tmp("old");
        put(&d.join("mods/a/romfs/x"), "m");
        assert!(flip(&d.join("mods")).unwrap().is_some());
        assert!(d.join("mods-131072/a/romfs/x").is_file());
        assert!(d.join("mods").join(MARKER).is_file()); // the newest update's folder, empty for now
        assert!(!has_files(&d.join("mods")));
        let _ = fs::remove_dir_all(&d);
    }

    #[test]
    fn empty_folder_is_claimed() {
        let d = tmp("empty");
        fs::create_dir_all(d.join("save")).unwrap();
        assert_eq!(flip(&d.join("save")).unwrap(), None);
        assert!(d.join("save").join(MARKER).is_file());
        assert!(!d.join("save-131072").exists());
        // an empty plain folder with a 1.2.0 test folder: the test folder becomes the plain one
        let e = tmp("empty_test");
        fs::create_dir_all(e.join("save")).unwrap();
        put(&e.join("save-1.2.0/account/a.meta"), "1.2.0");
        assert!(flip(&e.join("save")).unwrap().is_some());
        assert_eq!(fs::read_to_string(e.join("save/account/a.meta")).unwrap(), "1.2.0");
        let _ = fs::remove_dir_all(&d);
        let _ = fs::remove_dir_all(&e);
    }

    #[test]
    fn both_old_and_new_names_are_left_alone() {
        let d = tmp("clash");
        put(&d.join("save/account/a.meta"), "x");
        put(&d.join("save-131072/account/a.meta"), "y");
        assert!(flip(&d.join("save")).is_err());
        assert_eq!(fs::read_to_string(d.join("save/account/a.meta")).unwrap(), "x");
        assert!(!d.join("save").join(MARKER).exists());
        let _ = fs::remove_dir_all(&d);
    }

    #[test]
    fn marked_or_missing_folder_is_left_alone() {
        let d = tmp("marked");
        put(&d.join("save").join(MARKER), "1.2.0\n");
        put(&d.join("save/account/a.meta"), "x");
        assert_eq!(flip(&d.join("save")).unwrap(), None);
        assert_eq!(flip(&d.join("nothing")).unwrap(), None);
        assert!(!d.join("nothing").exists());
        let _ = fs::remove_dir_all(&d);
    }
}
