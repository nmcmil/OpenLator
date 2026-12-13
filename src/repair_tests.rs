//! Synthetic games only.
use super::*;
use crate::{
    TestDirectory, import_queue,
    importer::StoragePolicy,
    library_worker::{Request, Response, Worker},
    state::SaveContent,
};
use std::collections::HashMap;

type Files = BTreeMap<PathBuf, (Vec<u8>, SystemTime)>;

struct Device {
    root: TestDirectory,
    paths: Paths,
}
impl Device {
    fn new() -> Self {
        Self::in_home("home/someone")
    }
    /// Devices of different people's names keep the profile in different places.
    fn in_home(home: &str) -> Self {
        let root = TestDirectory::new();
        let paths = Paths::from_environment(&HashMap::new(), &root.0.join(home));
        paths.create().unwrap();
        let this = Self { root, paths };
        this.library();
        this
    }
    fn library(&self) -> Library {
        let mut library = Library::open(&self.paths.database()).unwrap();
        let systems = SystemDefinition::bundled().unwrap();
        library.synchronize_systems(&systems).unwrap();
        library
    }
    /// The person adds a game.
    fn add(&self, name: &str, bytes: &[u8]) -> Rom {
        let source = self.root.0.join("Downloads").join(name);
        std::fs::create_dir_all(source.parent().unwrap()).unwrap();
        std::fs::write(&source, bytes).unwrap();
        let mut library = self.library();
        let cancel = Cancellation::default();

        import_queue::enqueue_paths(&library, &[source], None, None, &cancel).unwrap();
        let done = import_queue::run_next(&mut library, &self.paths, StoragePolicy::Copy, &cancel)
            .unwrap();
        assert!(done.issue.is_none(), "{:?}", done.issue);
        library.rom_for_game(&done.game.unwrap()).unwrap().unwrap()
    }
    /// What a start does. The second half runs beside the window.
    fn start(&self) -> Found {
        let mut library = self.library();
        let mut found = saves(&mut library, &self.paths).unwrap();
        if needed(&library, &self.paths).unwrap() {
            found.add(games(&mut library, &self.paths, &Cancellation::default()).unwrap());
        }
        found
    }
    fn roms(&self) -> Vec<Rom> {
        self.library().roms().unwrap()
    }
    fn rom(&self, md5: &str) -> Option<Rom> {
        self.roms().into_iter().find(|r| r.md5 == md5)
    }
    fn save(&self, rom: &Rom) -> HardwareSave {
        HardwareSave::for_rom(&self.paths, rom)
    }
    fn state(&self, rom: &Rom, bytes: &[u8]) -> SaveState {
        let content = SaveContent {
            core: "example-core",
            version: None,
            bytes,
            name: Some("Before the boss"),
            preview: Some(b"picture"),
        };
        crate::state::create_save(&self.paths, &self.library(), rom, content).unwrap()
    }
    fn files(&self) -> Files {
        let (mut out, mut folders) = (Files::new(), vec![self.paths.data.clone()]);
        while let Some(folder) = folders.pop() {
            for entry in std::fs::read_dir(folder).unwrap() {
                let path = entry.unwrap().path();
                if path.is_dir() {
                    folders.push(path);
                } else {
                    let name = path.strip_prefix(&self.paths.data).unwrap().to_owned();
                    let time = path.metadata().unwrap().modified().unwrap();
                    out.insert(name, (std::fs::read(&path).unwrap(), time));
                }
            }
        }
        out
    }
    fn write(&self, files: &Files) {
        for (name, (bytes, time)) in files {
            let path = self.paths.data.join(name);
            std::fs::create_dir_all(path.parent().unwrap()).unwrap();
            std::fs::write(&path, bytes).unwrap();
            let file = std::fs::File::options().write(true).open(&path).unwrap();
            file.set_modified(*time).unwrap();
        }
    }
    fn copies(&self) -> usize {
        std::fs::read_dir(self.paths.library_copies()).map_or(0, Iterator::count)
    }
}
/// What the system's folder sync does: file by file, the newest wins.
fn folder_sync(a: &Device, b: &Device) {
    let mut newest = a.files();
    for (name, file) in b.files() {
        let older = newest.get(&name).is_none_or(|mine| mine.1 < file.1);
        if older {
            newest.insert(name, file);
        }
    }
    a.write(&newest);
    b.write(&newest);
}
fn pause() {
    std::thread::sleep(std::time::Duration::from_millis(5));
}
/// Nothing that was there is gone or different, the library aside.
fn nothing_lost(before: &Files, after: &Files) {
    for (name, file) in before {
        if !name.to_string_lossy().contains("sqlite3") {
            assert_eq!(after.get(name), Some(file), "{}", name.display());
        }
    }
}

#[test]
fn games_saves_and_states_come_back_after_the_library_was_replaced() {
    let (desk, sofa) = (Device::new(), Device::in_home("home/other"));
    let mine = sofa.add("Synthetic Quest (USA).gb", b"game of sofa");
    sofa.save(&mine).persist(b"progress").unwrap();
    let state = sofa.state(&mine, b"state");
    pause();
    let theirs = desk.add("Other Game.gb", b"game of desk");
    folder_sync(&desk, &sofa);
    assert!(sofa.rom(&mine.md5).is_none(), "the other library won");

    let before = sofa.files();
    let found = sofa.start();
    assert_eq!(found.games, ["Synthetic Quest"]);
    nothing_lost(&before, &sofa.files());
    let back = sofa.rom(&mine.md5).unwrap();
    assert_eq!((&back.id, &back.game_id), (&mine.id, &mine.game_id));
    assert_eq!(back.file_name, "Synthetic Quest (USA).gb");
    assert_eq!(sofa.save(&back).load().unwrap(), b"progress");
    let states = sofa.library().saves(Some(&back.id)).unwrap();
    assert_eq!(states.len(), 1);
    assert_eq!(states[0].id, state.id);
    assert_eq!(states[0].name.as_deref(), Some("Before the boss"));
    assert_eq!(states[0].timestamp, state.timestamp.floor());
    assert!(states[0].preview_path.as_ref().unwrap().is_file());
    let bytes = crate::state::load_save(&states[0], &back.md5, "example-core").unwrap();
    assert_eq!(bytes, b"state");
    assert_eq!(sofa.roms().len(), 2);
    assert_eq!(sofa.copies(), 1, "the library as it was is kept");
    // The copy is the library before the repair.
    let copy = std::fs::read_dir(sofa.paths.library_copies())
        .unwrap()
        .next()
        .unwrap();
    let copy = Library::open(&copy.unwrap().path()).unwrap();
    assert_eq!(copy.roms().unwrap().len(), 1);
    assert_eq!(copy.roms().unwrap()[0].id, theirs.id);

    // Once. And the other device agrees on what came back.
    let settled = sofa.files();
    assert_eq!(sofa.start(), Found::default());
    assert_eq!(sofa.files(), settled);
    assert_eq!(desk.start().games, ["Synthetic Quest"]);
    assert_eq!(desk.rom(&mine.md5).unwrap().id, mine.id);
}

#[test]
fn opening_the_library_does_not_change_it() {
    let desk = Device::new();
    desk.add("Synthetic.gb", b"game");
    let before = desk.files();
    pause();
    assert_eq!(desk.start(), Found::default());
    assert_eq!(desk.files(), before);
    assert_eq!(desk.copies(), 0);
}

#[test]
fn a_game_the_person_removed_stays_removed() {
    let desk = Device::new();
    let rom = desk.add("Synthetic.gb", b"game");
    desk.save(&rom).persist(b"progress").unwrap();
    desk.library().remove_game(&rom.game_id).unwrap();
    assert!(rom.file_path.is_file());
    assert_eq!(desk.start().games, Vec::<String>::new());
    assert!(desk.roms().is_empty());
    // Removed by a version that did not note it: the import says it was here.
    let forget = |device: &Device| {
        let library = device.library();
        library
            .connection
            .execute("DELETE FROM removed_games", [])
            .unwrap();
    };
    forget(&desk);
    assert!(desk.start().games.is_empty() && desk.roms().is_empty());
    // Another game of that name does not hide one that was lost.
    let listed = desk.add("Synthetic.gb", b"another game");
    assert_ne!(listed.file_path, rom.file_path);
    assert_eq!(desk.start().games, ["Synthetic"]);
    // Adding it again is what brings it back; removing it counts again.
    let again = desk.rom(&rom.md5).unwrap();
    assert_eq!(desk.save(&again).load().unwrap(), b"progress");
    desk.library().remove_game(&again.game_id).unwrap();
    assert!(desk.start().games.is_empty());
    let added = desk.add("Synthetic.gb", b"game");
    assert_eq!(desk.start().games, Vec::<String>::new());
    assert_eq!(desk.rom(&rom.md5).unwrap().id, added.id);
}

#[test]
fn a_save_from_the_same_game_under_another_id_is_taken_only_into_an_empty_place() {
    let (desk, sofa) = (Device::new(), Device::in_home("home/other"));
    let theirs = sofa.add("Synthetic.gb", b"game");
    sofa.save(&theirs).persist(b"from sofa").unwrap();
    let state = sofa.state(&theirs, b"state");
    let time = sofa.save(&theirs).modified();
    pause();
    let mine = desk.add("Synthetic.gb", b"game");
    folder_sync(&desk, &sofa);
    assert_ne!(mine.id, theirs.id);

    let before = sofa.files();
    let found = sofa.start();
    assert_eq!(
        (found.games.len(), found.saves, found.states, found.left),
        (0, 1, 1, 0)
    );
    nothing_lost(&before, &sofa.files());
    let rom = sofa.rom(&mine.md5).unwrap();
    assert_eq!(rom.id, mine.id);
    assert_eq!(sofa.save(&rom).load().unwrap(), b"from sofa");
    assert_eq!(sofa.save(&rom).modified(), time);
    let back = sofa.library().save(&state.id).unwrap().unwrap();
    assert_eq!(back.rom_id, mine.id);
    assert_eq!(
        crate::state::load_save(&back, &rom.md5, "example-core").unwrap(),
        b"state"
    );
    assert!(crate::state::load_save(&back, "another", "example-core").is_err());

    // The desk has a save of its own: both stay, and one is counted as left.
    desk.save(&mine).persist(b"from desk").unwrap();
    let before = desk.files();
    let found = desk.start();
    assert_eq!((found.saves, found.left), (0, 1));
    nothing_lost(&before, &desk.files());
    assert_eq!(desk.save(&mine).load().unwrap(), b"from desk");
}

#[test]
fn a_save_without_a_label_is_known_from_a_state_or_a_library_copy() {
    for by_state in [true, false] {
        let desk = Device::new();
        let rom = desk.add("Synthetic.gb", b"game");
        let other = crate::new_id();
        // As versions before this one left it.
        let slot = desk.paths.battery_saves().join(format!("{other}.sav"));
        std::fs::write(&slot, b"old progress").unwrap();
        assert_eq!(desk.start().left, 1, "nobody knows it yet");
        if by_state {
            let old = Rom {
                id: other.clone(),
                ..rom.clone()
            };
            let state = desk.state(&rom, b"state");
            let info = state.file_path.join("Info.json");
            let text = std::fs::read_to_string(&info).unwrap();
            std::fs::write(&info, text.replace(&rom.id, &old.id)).unwrap();
        } else {
            let library = desk.library();
            library
                .connection
                .execute_batch("PRAGMA foreign_keys=OFF")
                .unwrap();
            let rename = "UPDATE roms SET id=? WHERE id=?";
            library
                .connection
                .execute(rename, [&other, &rom.id])
                .unwrap();
            let paths = &desk.paths;
            Safe { paths, done: false }.keep(&library).unwrap();
            library
                .connection
                .execute(rename, [&rom.id, &other])
                .unwrap();
        }
        let found = desk.start();
        assert_eq!((found.saves, found.left), (1, 0), "{by_state}");
        assert_eq!(desk.save(&rom).load().unwrap(), b"old progress");
    }
}

#[test]
fn an_interrupted_save_counts_and_a_damaged_label_is_written_again() {
    let desk = Device::new();
    let rom = desk.add("Synthetic.gb", b"game");
    let save = desk.save(&rom);
    save.persist(b"first").unwrap();
    let label = save.path().with_extension("json");
    assert!(label.is_file());
    std::fs::write(&label, b"{\"romM").unwrap();
    desk.start();
    let labels = hardware_save::labels(&desk.paths.battery_saves());
    assert_eq!(labels[0].1.rom_md5, rom.md5);
    // Only the backup is left of it; the game gets a new id.
    let backup = save.path().with_file_name(format!("{}.sav.bak", rom.id));
    std::fs::rename(save.path(), &backup).unwrap();
    desk.library().remove_game(&rom.game_id).unwrap();
    let again = desk.add("Synthetic.gb", b"game");
    assert_ne!(again.id, rom.id);
    assert_eq!(desk.start().saves, 1);
    assert_eq!(desk.save(&again).load().unwrap(), b"first");
    assert!(backup.is_file());
}

#[test]
fn only_game_files_are_taken_and_a_disc_is_one_game() {
    let desk = Device::new();
    let file = |name: &str, bytes: &[u8]| {
        let path = desk.paths.roms().join(name);
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        std::fs::write(path, bytes).unwrap();
    };
    let psx = "openemu.system.psx";
    file(&format!("{psx}/Set.m3u"), b"Disc 1.cue\nDisc 2.cue\n");
    for disc in 1..3 {
        let sheet = format!("FILE \"Disc {disc}.bin\" BINARY\n  TRACK 01 MODE2/2352\n");
        file(&format!("{psx}/Disc {disc}.cue"), sheet.as_bytes());
        file(&format!("{psx}/Disc {disc}.bin"), b"track");
    }
    file("openemu.system.gb/notes.txt", b"text");
    file("openemu.system.gb/Empty.gb", b"");
    file("openemu.system.gb/.half.gb", b"half");
    file("openemu.system.gb/Folder.gb/inner.gb", b"inner");
    file("unknown/Game.gb", b"game");
    file("Loose.gb", b"game");
    std::os::unix::fs::symlink(
        desk.paths.roms().join("Loose.gb"),
        desk.paths.roms().join("openemu.system.gb/Link.gb"),
    )
    .unwrap();
    assert_eq!(desk.start().games, ["Set"]);
    assert_eq!(desk.roms().len(), 1);
    assert_eq!(desk.start(), Found::default());
}

#[test]
fn a_second_copy_of_a_game_adds_nothing_and_a_moved_file_is_found() {
    let desk = Device::new();
    let rom = desk.add("Synthetic.gb", b"game");
    let moved = rom.file_path.with_file_name("Renamed.gb");
    std::fs::copy(&rom.file_path, &moved).unwrap();
    assert_eq!(desk.start(), Found::default());
    assert_eq!(desk.copies(), 0);
    std::fs::remove_file(&rom.file_path).unwrap();
    let found = desk.start();
    assert_eq!((found.located, found.games.len()), (1, 0));
    let found = desk.rom(&rom.md5).unwrap();
    assert_eq!((found.id, found.file_path), (rom.id, moved));
    assert_eq!(desk.roms().len(), 1);
}

#[test]
fn paths_of_another_home_folder_are_found_here_and_left_as_they_are() {
    let (desk, sofa) = (Device::new(), Device::in_home("home/other"));
    let rom = desk.add("Synthetic.gb", b"game");
    let state = desk.state(&rom, b"state");
    let shot = desk
        .paths
        .screenshots()
        .join(format!("{}.png", crate::new_id()));
    std::fs::write(&shot, b"picture").unwrap();
    desk.library()
        .reconcile_screenshots(&desk.paths.screenshots())
        .unwrap();
    let titled = "UPDATE screenshots SET rom_id=?";
    desk.library()
        .connection
        .execute(titled, [&rom.id])
        .unwrap();
    let files = desk.files();
    sofa.write(&files);
    let elsewhere = desk.paths.data.with_file_name("gone");
    std::fs::rename(&desk.paths.data, &elsewhere).unwrap();

    assert_eq!(sofa.start(), Found::default());
    let here = sofa.rom(&rom.md5).unwrap();
    assert!(here.file_path.starts_with(&sofa.paths.data) && here.file_path.is_file());
    let save = sofa.library().save(&state.id).unwrap().unwrap();
    assert!(save.file_path.starts_with(&sofa.paths.data));
    assert!(save.preview_path.unwrap().is_file());
    let library = sofa.library();
    assert_eq!(
        library
            .reconcile_screenshots(&sofa.paths.screenshots())
            .unwrap(),
        0
    );
    let shots = library.screenshots(None, 10, 0).unwrap();
    assert_eq!(shots[0].rom_id.as_deref(), Some(rom.id.as_str()));
    drop(library);
    assert_eq!(
        sofa.files()[Path::new("Library.sqlite3")],
        files[Path::new("Library.sqlite3")]
    );
}

#[test]
fn two_devices_give_a_game_nobody_remembers_the_same_ids() {
    let ids = [Device::new(), Device::in_home("home/other")].map(|device| {
        let folder = device.paths.roms().join("openemu.system.gb");
        std::fs::create_dir_all(&folder).unwrap();
        std::fs::write(folder.join("Synthetic-12345678.gb"), b"game").unwrap();
        assert_eq!(device.start().games, ["Synthetic-12345678"]);
        let rom = device.roms().remove(0);
        assert!(uuid::Uuid::parse_str(&rom.game_id).is_ok());
        (rom.id, rom.game_id)
    });
    assert_eq!(ids[0], ids[1]);
    assert_ne!(ids[0].0, ids[0].1);
}

#[test]
fn without_a_copy_of_the_library_nothing_changes() {
    let desk = Device::new();
    let folder = desk.paths.roms().join("openemu.system.gb");
    std::fs::create_dir_all(&folder).unwrap();
    std::fs::write(folder.join("Synthetic.gb"), b"game").unwrap();
    std::fs::write(desk.paths.library_copies(), b"in the way").unwrap();
    let before = desk.files();
    assert!(desk.start().games.is_empty());
    assert_eq!(desk.files(), before);
    // Looked at again once there is room.
    std::fs::remove_file(desk.paths.library_copies()).unwrap();
    assert_eq!(desk.start().games, ["Synthetic"]);
}

#[test]
fn names_lose_only_what_the_importer_added() {
    let md5 = "1A2B3C4D00000000";
    assert_eq!(plain_name("Game-1a2b3c4d.gb", Some(md5)), "Game.gb");
    assert_eq!(plain_name("Game-1a2b3c4d-2.gb", Some(md5)), "Game.gb");
    assert_eq!(
        plain_name("Game-11111111.gb", Some(md5)),
        "Game-11111111.gb"
    );
    assert_eq!(plain_name("Game-11111111.gb", None), "Game.gb");
    assert_eq!(plain_name("Game-2.gb", None), "Game-2.gb");
    assert_eq!(plain_name("-1a2b3c4d", None), "-1a2b3c4d");
}

#[test]
fn the_worker_reports_what_is_lost_and_the_importer_puts_it_back() {
    let desk = Device::new();
    let folder = desk.paths.roms().join("openemu.system.gb");
    std::fs::create_dir_all(&folder).unwrap();
    std::fs::write(folder.join("Synthetic.gb"), b"game").unwrap();
    let (wake, woken) = std::sync::mpsc::channel();
    let reply = |worker: &Worker| loop {
        if let Some(reply) = worker.try_reply() {
            return reply.result.unwrap();
        }
        woken
            .recv_timeout(std::time::Duration::from_secs(10))
            .unwrap();
    };
    let signal = wake.clone();
    let worker = Worker::spawn(desk.paths.clone(), move || {
        let _ = signal.send(());
    })
    .unwrap();
    let Response::Ready(inventory) = reply(&worker) else {
        panic!("not ready")
    };
    assert!(inventory.loose);
    let importer = Worker::spawn_importer(desk.paths.clone(), move || {
        let _ = wake.send(());
    })
    .unwrap();
    let Response::Ready(inventory) = reply(&importer) else {
        panic!("not ready")
    };
    assert!(!inventory.loose);
    importer.submit(Request::FindGames).unwrap();
    let Response::Found(found) = reply(&importer) else {
        panic!("not found")
    };
    let message = "Synthetic was missing from the library and is back";
    assert_eq!(found.message().as_deref(), Some(message));
}

/// Two devices, the folder sync of the system between them, and every order of
/// adding, playing, saving, removing and starting.
#[test]
fn whatever_the_order_no_game_and_no_save_is_out_of_reach() {
    struct Dice(u64);
    impl Dice {
        fn roll(&mut self, sides: u64) -> u64 {
            self.0 = self
                .0
                .wrapping_mul(6_364_136_223_846_793_005)
                .wrapping_add(1_442_695_040_888_963_407);
            (self.0 >> 33) % sides
        }
    }
    for seed in 0..60 {
        let mut dice = Dice(seed);
        let devices = [Device::new(), Device::in_home("home/other")];
        let mut removed = BTreeSet::new();
        let mut played: BTreeMap<String, BTreeSet<Vec<u8>>> = BTreeMap::new();
        for step in 0..14 {
            pause();
            let device = &devices[dice.roll(2) as usize];
            let game = dice.roll(4);
            let bytes = format!("synthetic game {game}").into_bytes();
            let md5 = crate::repair::tests::md5(&bytes);
            match dice.roll(8) {
                0..=2 => {
                    device.start();
                    device.add(&format!("Game {game}.gb"), &bytes);
                }
                3 | 4 => {
                    device.start();
                    if let Some(rom) = device.rom(&md5) {
                        let save = format!("save {seed} {step}").into_bytes();
                        device.save(&rom).load().unwrap();
                        device.save(&rom).persist(&save).unwrap();
                        device.state(&rom, &save);
                        played.entry(md5).or_default().insert(save);
                    }
                }
                5 => {
                    device.start();
                    if let Some(rom) = device.rom(&md5) {
                        device.library().remove_game(&rom.game_id).unwrap();
                        removed.insert(md5);
                    }
                }
                _ => folder_sync(&devices[0], &devices[1]),
            }
        }
        folder_sync(&devices[0], &devices[1]);
        for device in &devices {
            let before = device.files();
            device.start();
            nothing_lost(&before, &device.files());
            let again = device.files();
            let copies = device.copies();
            device.start();
            assert_eq!(device.files(), again, "seed {seed}: it settles");
            assert_eq!(device.copies(), copies);
            let mut seen = BTreeSet::new();
            let states = device.library().saves(None).unwrap();
            for rom in device.roms() {
                assert!(seen.insert(rom.md5.clone()), "seed {seed}: listed twice");
                assert!(rom.file_path.is_file(), "seed {seed}");
                if let Some(saves) = played.get(&rom.md5) {
                    let save = device.save(&rom).load().unwrap();
                    assert!(saves.contains(&save), "seed {seed}: no save");
                    let here = states.iter().filter(|s| s.rom_id == rom.id).count();
                    assert_eq!(here, saves.len(), "seed {seed}: states");
                }
            }
            for entry in std::fs::read_dir(device.paths.roms().join("openemu.system.gb"))
                .into_iter()
                .flatten()
            {
                let md5 = md5(&std::fs::read(entry.unwrap().path()).unwrap());
                let listed = seen.contains(&md5) || removed.contains(&md5);
                assert!(listed, "seed {seed}: a game is lost");
            }
        }
    }
}
fn md5(bytes: &[u8]) -> String {
    use md5::{Digest, Md5};
    format!("{:X}", Md5::digest(bytes))
}

#[test]
fn of_several_saves_the_newest_is_taken_and_a_backup_is_a_save() {
    let desk = Device::new();
    let rom = desk.add("Synthetic.gb", b"game");
    let label = format!("{{\"romMD5\":\"{}\",\"gameID\":null}}", rom.md5);
    let orphan = |id: &str, bytes: &[u8], age: u64| {
        let path = desk.paths.battery_saves().join(format!("{id}.sav"));
        std::fs::write(&path, bytes).unwrap();
        std::fs::write(path.with_extension("json"), &label).unwrap();
        let file = std::fs::File::options().write(true).open(&path).unwrap();
        let time = SystemTime::now() - std::time::Duration::from_secs(age);
        file.set_modified(time).unwrap();
    };
    // By name the newest is neither first nor last.
    orphan("10000000-0000-4000-8000-000000000000", b"oldest", 300);
    orphan("20000000-0000-4000-8000-000000000000", b"newest", 100);
    orphan("30000000-0000-4000-8000-000000000000", b"older", 200);
    let backup = desk.save(&rom).path().with_extension("sav.bak");
    std::fs::write(&backup, b"cut off").unwrap();
    let found = desk.start();
    assert_eq!((found.saves, found.left), (0, 3));
    assert_eq!(desk.save(&rom).load().unwrap(), b"cut off");
    std::fs::remove_file(&backup).unwrap();
    let found = desk.start();
    assert_eq!((found.saves, found.left), (1, 2));
    assert_eq!(desk.save(&rom).load().unwrap(), b"newest");
}

#[test]
#[ignore = "a measurement"]
fn a_start_with_a_large_library_is_quick() {
    let desk = Device::new();
    let rom = desk.add("Synthetic.gb", b"game");
    let mut library = desk.library();
    for index in 0..8000 {
        let path = rom.file_path.with_file_name(format!("Game {index}.gb"));
        std::fs::write(&path, format!("game {index}")).unwrap();
        let game = Game {
            id: crate::new_id(),
            ..library.game(&rom.game_id).unwrap().unwrap()
        };
        let other = Rom {
            id: crate::new_id(),
            game_id: game.id.clone(),
            md5: md5(format!("game {index}").as_bytes()),
            file_path: path,
            ..rom.clone()
        };
        library.insert_game(&game, &other, None).unwrap();
        if index % 8 == 0 {
            desk.save(&other).persist(b"progress").unwrap();
            std::fs::remove_file(desk.save(&other).path().with_extension("json")).unwrap();
        }
    }
    for what in ["first", "second"] {
        let start = std::time::Instant::now();
        saves(&mut library, &desk.paths).unwrap();
        assert!(!needed(&library, &desk.paths).unwrap());
        println!("{what} start: {:?}", start.elapsed());
    }
}

#[test]
fn a_save_being_made_while_games_come_back_is_left_alone() {
    let desk = Device::new();
    let playing = desk.add("Playing.gb", b"a game being played");
    let lost = playing.file_path.with_file_name("Lost.gb");
    std::fs::write(lost, b"a lost game").unwrap();
    // On disk and not recorded yet, as in the middle of a save.
    let state = desk.state(&playing, b"state");
    let mut library = desk.library();
    library
        .connection
        .execute("DELETE FROM save_states", [])
        .unwrap();
    let found = games(&mut library, &desk.paths, &Cancellation::default()).unwrap();
    assert_eq!((found.games.len(), found.states), (1, 0));
    assert!(library.saves(None).unwrap().is_empty());
    library.insert_save(&state).unwrap();
    // Recorded already: no error, which would take the save back.
    library.insert_save(&state).unwrap();
    assert_eq!(library.saves(None).unwrap().len(), 1);
}
