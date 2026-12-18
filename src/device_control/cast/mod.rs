//! Chromecast state machine, receiver cache, and protocol helpers for rock-esp32.
//! Split by responsibility: state/cache, protocol message constructors and
//! response classification; the public surface is re-exported here.

mod messages;
mod state;
mod status;

#[cfg(test)]
mod tests;

pub use messages::*;
pub use state::*;
pub use status::*;
