use smithay_client_toolkit::shell::wlr_layer::{
    Anchor, KeyboardInteractivity, Layer, LayerSurface,
};
use wayland_client::globals::{Global, GlobalList};

/// Keep the companion namespace on compositors that use it for layer rules.
pub fn overlay_namespace<'a>(name: &'a str, globals: &GlobalList) -> &'a str {
    globals
        .contents()
        .with_list(|list| namespace_for(name, list))
}

fn namespace_for<'a>(name: &'a str, globals: &[Global]) -> &'a str {
    // KWin scales normal windows and fades OSDs on map/unmap. Utility avoids
    // both effects without changing the layer or keyboard interactivity.
    if globals
        .iter()
        .any(|g| g.interface == "org_kde_plasma_shell")
    {
        "utility"
    } else {
        name
    }
}

pub struct OverlayLayerState {
    anchor: Anchor,
    size: (u32, u32),
    exclusive_zone: i32,
    pub keyboard: KeyboardInteractivity,
}

impl OverlayLayerState {
    pub fn full_output(keyboard: KeyboardInteractivity) -> Self {
        Self {
            anchor: Anchor::TOP | Anchor::BOTTOM | Anchor::LEFT | Anchor::RIGHT,
            size: (0, 0),
            exclusive_zone: -1,
            keyboard,
        }
    }

    pub fn top_left(size: (u32, u32)) -> Self {
        Self {
            anchor: Anchor::TOP | Anchor::LEFT,
            size,
            exclusive_zone: 0,
            keyboard: KeyboardInteractivity::None,
        }
    }

    pub fn apply(&self, layer: &LayerSurface) {
        // Layer-shell resets all role state on unmap, including the layer itself.
        layer.set_layer(Layer::Overlay);
        layer.set_anchor(self.anchor);
        layer.set_size(self.size.0, self.size.1);
        layer.set_exclusive_zone(self.exclusive_zone);
        layer.set_margin(0, 0, 0, 0);
        layer.set_keyboard_interactivity(self.keyboard);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_plasma_overrides_the_companion_namespace() {
        let mut globals = [Global {
            name: 1,
            interface: "zwlr_layer_shell_v1".into(),
            version: 1,
        }];
        assert_eq!(namespace_for("companion", &globals), "companion");
        globals[0].interface = "org_kde_plasma_shell".into();
        assert_eq!(namespace_for("companion", &globals), "utility");
    }
}
