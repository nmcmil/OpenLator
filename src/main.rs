// SPDX-License-Identifier: BSD-3-Clause
use openlator::application::{Application, Config};
fn main() {
    let result = (|| {
        let (application, ui) = Application::create(Config::current()?)?;
        application.run(&ui, &std::env::args_os().collect::<Vec<_>>())
    })();
    match result {
        Ok(code) => std::process::exit(code),
        Err(error) => {
            eprintln!("OpenLator: {error}");
            std::process::exit(1);
        }
    }
}
