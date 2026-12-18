use std::path::PathBuf;

#[path = "device_control_contract/cast.rs"]
mod cast;
#[path = "device_control_contract/catalog.rs"]
mod catalog;
#[path = "device_control_contract/core.rs"]
mod core;
#[path = "device_control_contract/dashboard.rs"]
mod dashboard;
#[path = "device_control_contract/player.rs"]
mod player;

fn rockserver_root() -> PathBuf {
    std::env::var_os("ROCKSERVER_ROOT")
        .map(PathBuf::from)
        .or_else(|| {
            PathBuf::from(env!("CARGO_MANIFEST_DIR"))
                .parent()
                .map(|p| p.join("rockserver"))
        })
        .expect("set ROCKSERVER_ROOT to the RockServer checkout")
}

fn fixture(name: &str) -> Vec<u8> {
    let root = rockserver_root();
    std::fs::read(root.join("tests/fixtures/device-control/v1").join(name))
        .expect("canonical RockServer fixture must be readable")
}

fn dashboard_fixture(name: &str) -> Vec<u8> {
    let root = rockserver_root();
    std::fs::read(root.join("tests/fixtures/dashboard/v1").join(name))
        .expect("canonical RockServer dashboard fixture must be readable")
}
