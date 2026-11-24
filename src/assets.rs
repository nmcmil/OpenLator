// SPDX-License-Identifier: BSD-3-Clause
//! Resolve credited packaged images on a library worker, never GTK's thread.
use crate::{Result, domain::SystemDefinition, paths::Paths};
use std::{
    collections::BTreeMap,
    path::{Path, PathBuf},
};
#[derive(Default, Debug, Clone)]
pub struct SystemAssets {
    pub icon: Option<String>,
    pub controller: Option<String>,
}
/// The bundled SDL_GameControllerDB for pads SDL does not know itself.
pub fn controller_database(paths: &Paths) -> Option<PathBuf> {
    resource_roots(paths)
        .into_iter()
        .map(|root| root.join("gamecontrollerdb.txt"))
        .find(|path| path.is_file())
}
pub fn discover(
    paths: &Paths,
    systems: &[SystemDefinition],
) -> Result<BTreeMap<String, SystemAssets>> {
    let roots = resource_roots(paths);
    let image = |folder: &str, name: Option<&str>| -> Option<String> {
        let name =
            name.filter(|name| !name.is_empty() && !name.contains(['/', '\\']) && *name != "..")?;
        roots
            .iter()
            .map(|root| root.join(folder).join(format!("{name}.png")))
            .find(|path| path.is_file())
            .and_then(|path| path.to_str().map(str::to_owned))
    };
    Ok(systems
        .iter()
        .map(|system| {
            (
                system.id.clone(),
                SystemAssets {
                    icon: image("Systems", system.icon_name.as_deref()),
                    controller: image(
                        "Controllers",
                        system
                            .controller
                            .as_ref()
                            .and_then(|controller| controller.image_name.as_deref()),
                    ),
                },
            )
        })
        .collect())
}
fn resource_roots(paths: &Paths) -> Vec<PathBuf> {
    let mut roots = Vec::<PathBuf>::new();
    if let Some(root) = std::env::var_os("OE_RESOURCE_ROOT")
        .map(PathBuf::from)
        .filter(|path| path.is_absolute())
    {
        roots.push(root);
    }
    roots.extend(
        paths
            .system_data
            .iter()
            .map(|root| root.join(crate::paths::PROFILE)),
    );
    if let Some(parent) = std::env::current_exe()
        .ok()
        .and_then(|path| path.parent().map(Path::to_owned))
    {
        roots.push(parent.join("Resources"));
    }
    roots
}
