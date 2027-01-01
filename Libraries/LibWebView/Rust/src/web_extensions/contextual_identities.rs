/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

//! The Hub's side of the contextualIdentities API, whose identities are the containers of the browser. The Hub keeps
//! them; this reads the arguments of a call, and says what the Hub changes for it.
// https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities

use serde_json::{Map, Value, json};

use super::cookies::{container_of_store_id, store_id};
use super::tabs::optional_string;

/// The colors that a container can have, with their codes, as other browsers name them.
const COLORS: [(&str, &str); 9] = [
    ("blue", "#37adff"),
    ("turquoise", "#00c79a"),
    ("green", "#51cd00"),
    ("yellow", "#ffcb00"),
    ("orange", "#ff9f00"),
    ("red", "#ff613d"),
    ("pink", "#ff4bda"),
    ("purple", "#af51f5"),
    ("toolbar", "#7c7c7d"),
];

/// The icons that a container can have, as other browsers name them.
const ICONS: [&str; 13] = [
    "fingerprint",
    "briefcase",
    "dollar",
    "cart",
    "circle",
    "gift",
    "vacation",
    "food",
    "fruit",
    "pet",
    "tree",
    "chill",
    "fence",
];

/// The longest name of a container that an extension may set, in characters.
pub const MAX_NAME_LENGTH: usize = 1024;

/// A container of the browser, as the Hub describes it in JSON.
#[derive(Clone, Debug, PartialEq)]
pub struct Container {
    pub id: u32,
    pub name: String,
    pub color: String,
    pub icon: String,
}

impl Container {
    /// Reads a container that the Hub describes, or none if the JSON is not one.
    pub fn from_json(json: &Value) -> Option<Self> {
        let string = |key: &str| json.get(key).and_then(Value::as_str).map(str::to_owned);
        Some(Self {
            id: json.get("id").and_then(Value::as_u64)?.try_into().ok()?,
            name: string("name")?,
            color: string("color")?,
            icon: string("icon")?,
        })
    }

    // https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities/ContextualIdentity
    pub fn to_identity_json(&self) -> Value {
        let color_code = COLORS
            .iter()
            .find(|(name, _)| *name == self.color)
            .map_or(COLORS[0].1, |(_, code)| *code);
        json!({
            "cookieStoreId": store_id(self.id),
            "name": self.name,
            "color": self.color,
            "colorCode": color_code,
            "icon": self.icon,
            // FIXME: Serve the icons at these URLs. The browser draws a container by its color alone so far.
            "iconUrl": format!("resource://usercontext-content/{}.svg", self.icon),
        })
    }
}

/// What the Hub does for a call of the contextualIdentities API.
#[derive(Debug, PartialEq)]
pub enum Outcome {
    /// The call resolves with the value.
    Result(Value),
    /// The Hub makes the container, and the call resolves with it. The ID is not used.
    Create(Container),
    /// The Hub gives the container with the ID the rest, and the call resolves with it.
    Update(Container),
    /// The Hub closes the tabs of the container and removes it, and the call resolves with it.
    Remove(Container),
    /// The Hub moves the containers to the position among the others, or to the end.
    Move { ids: Vec<u32>, position: Option<u32> },
}

fn invalid_identity(id: &str) -> String {
    format!(
        "Invalid contextual identity: {}",
        id.chars().take(64).collect::<String>()
    )
}

fn find<'a>(id: &Value, containers: &'a [Container]) -> Result<&'a Container, String> {
    let id = id.as_str().ok_or("The cookie store ID is not a string")?;
    container_of_store_id(id)
        .and_then(|container| containers.iter().find(|known| known.id == container))
        .ok_or_else(|| invalid_identity(id))
}

/// The properties of an identity that the details give, each checked.
struct Properties<'a> {
    name: Option<&'a str>,
    color: Option<&'a str>,
    icon: Option<&'a str>,
}

fn properties(details: &Value) -> Result<Properties<'_>, String> {
    let details: &Map<String, Value> = details.as_object().ok_or("The details are not an object")?;
    if let Some(key) = details
        .keys()
        .find(|key| !matches!(key.as_str(), "name" | "color" | "icon"))
    {
        return Err(format!(
            "Unexpected property \"{}\"",
            key.chars().take(64).collect::<String>()
        ));
    }
    let shown = |text: &str| text.chars().take(64).collect::<String>();
    let name = optional_string(details, "name")?;
    if name.is_some_and(|name| name.is_empty() || name.chars().nth(MAX_NAME_LENGTH).is_some()) {
        return Err("Invalid name".to_owned());
    }
    let color = optional_string(details, "color")?;
    if let Some(color) = color.filter(|color| COLORS.iter().all(|(name, _)| name != color)) {
        return Err(format!("Invalid color \"{}\"", shown(color)));
    }
    let icon = optional_string(details, "icon")?;
    if let Some(icon) = icon.filter(|icon| !ICONS.contains(icon)) {
        return Err(format!("Invalid icon \"{}\"", shown(icon)));
    }
    Ok(Properties { name, color, icon })
}

/// Runs the function of the API with the arguments, given the containers in their order.
pub fn handle(function: &str, arguments: &[Value], containers: &[Container]) -> Result<Outcome, String> {
    match (function, arguments) {
        // https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities/get
        ("get", [id]) => Ok(Outcome::Result(find(id, containers)?.to_identity_json())),
        // https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities/query
        ("query", [details]) => {
            let details = details.as_object().ok_or("The details are not an object")?;
            let name = optional_string(details, "name")?;
            Ok(Outcome::Result(
                containers
                    .iter()
                    .filter(|container| name.is_none_or(|name| container.name == name))
                    .map(Container::to_identity_json)
                    .collect(),
            ))
        }
        // https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities/create
        ("create", [details]) => {
            let properties = properties(details)?;
            let required = |value: Option<&str>, key: &str| {
                value
                    .map(str::to_owned)
                    .ok_or_else(|| format!("Property \"{key}\" is required"))
            };
            Ok(Outcome::Create(Container {
                id: 0,
                name: required(properties.name, "name")?,
                color: required(properties.color, "color")?,
                icon: required(properties.icon, "icon")?,
            }))
        }
        // https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities/update
        ("update", [id, details]) => {
            let container = find(id, containers)?;
            let properties = properties(details)?;
            let updated = |value: Option<&str>, current: &str| value.unwrap_or(current).to_owned();
            Ok(Outcome::Update(Container {
                id: container.id,
                name: updated(properties.name, &container.name),
                color: updated(properties.color, &container.color),
                icon: updated(properties.icon, &container.icon),
            }))
        }
        // https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities/remove
        ("remove", [id]) => Ok(Outcome::Remove(find(id, containers)?.clone())),
        // https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities/move
        ("move", [ids, position]) => {
            let ids = match ids {
                Value::Array(ids) => ids.as_slice(),
                id => std::slice::from_ref(id),
            };
            let mut moved: Vec<u32> = Vec::new();
            for id in ids {
                let id = find(id, containers)?.id;
                if moved.contains(&id) {
                    return Err(invalid_identity(&store_id(id)));
                }
                moved.push(id);
            }
            let position = match position.as_i64() {
                Some(-1) => None,
                Some(position) => {
                    let position = u32::try_from(position).map_err(|_| format!("Invalid position {position}"))?;
                    if position as usize > containers.len() - moved.len() {
                        return Err(format!("Invalid position {position}"));
                    }
                    Some(position)
                }
                None => return Err("The position is not an integer".to_owned()),
            };
            Ok(Outcome::Move { ids: moved, position })
        }
        // https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities/getSupportedColors
        ("getSupportedColors", []) => Ok(Outcome::Result(COLORS.iter().map(|(name, _)| *name).collect())),
        // https://developer.mozilla.org/en-US/docs/Mozilla/Add-ons/WebExtensions/API/contextualIdentities/getSupportedIcons
        ("getSupportedIcons", []) => Ok(Outcome::Result(ICONS.iter().copied().collect())),
        (
            "get" | "query" | "create" | "update" | "remove" | "move" | "getSupportedColors" | "getSupportedIcons",
            _,
        ) => Err("Wrong number of arguments".to_owned()),
        _ => Err(format!("contextualIdentities.{function}() is not supported")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn container(id: u32, name: &str) -> Container {
        Container {
            id,
            name: name.to_owned(),
            color: "red".to_owned(),
            icon: "cart".to_owned(),
        }
    }

    fn call(function: &str, arguments: Value) -> Result<Outcome, String> {
        let containers = [container(1, "Work"), container(3, "Home"), container(4, "Work")];
        handle(function, arguments.as_array().unwrap(), &containers)
    }

    #[test]
    fn identities_are_found_by_store_and_name() {
        assert_eq!(
            call("get", json!(["firefox-container-3"])),
            Ok(Outcome::Result(json!({
                "cookieStoreId": "firefox-container-3",
                "name": "Home",
                "color": "red",
                "colorCode": "#ff613d",
                "icon": "cart",
                "iconUrl": "resource://usercontext-content/cart.svg",
            })))
        );
        for id in [
            "firefox-default",
            "firefox-private",
            "firefox-container-2",
            "firefox-container-03",
            "3",
        ] {
            assert_eq!(
                call("get", json!([id])),
                Err(format!("Invalid contextual identity: {id}"))
            );
        }
        let stores = |details: Value| match call("query", json!([details])) {
            Ok(Outcome::Result(Value::Array(found))) => found
                .iter()
                .map(|identity| identity["cookieStoreId"].as_str().unwrap().to_owned())
                .collect::<Vec<_>>(),
            other => panic!("{other:?}"),
        };
        assert_eq!(stores(json!({})).len(), 3);
        assert_eq!(
            stores(json!({ "name": "Work" })),
            ["firefox-container-1", "firefox-container-4"]
        );
        assert!(stores(json!({ "name": "work" })).is_empty());
    }

    #[test]
    fn identities_are_created_and_changed_with_known_colors_and_icons() {
        assert_eq!(
            call(
                "create",
                json!([{ "name": "Bank", "color": "green", "icon": "dollar" }])
            ),
            Ok(Outcome::Create(Container {
                id: 0,
                name: "Bank".to_owned(),
                color: "green".to_owned(),
                icon: "dollar".to_owned(),
            }))
        );
        for (details, error) in [
            (
                json!({ "name": "Bank", "color": "green" }),
                "Property \"icon\" is required",
            ),
            (
                json!({ "name": "Bank", "color": "beige", "icon": "dollar" }),
                "Invalid color \"beige\"",
            ),
            (
                json!({ "name": "Bank", "color": "green", "icon": "bank" }),
                "Invalid icon \"bank\"",
            ),
            (
                json!({ "name": "", "color": "green", "icon": "dollar" }),
                "Invalid name",
            ),
            (json!({ "id": 3 }), "Unexpected property \"id\""),
        ] {
            assert_eq!(call("create", json!([details])), Err(error.to_owned()));
        }
        assert_eq!(
            call("update", json!(["firefox-container-3", { "color": "blue" }])),
            Ok(Outcome::Update(Container {
                color: "blue".to_owned(),
                ..container(3, "Home")
            }))
        );
        assert!(call("update", json!(["firefox-container-9", { "color": "blue" }])).is_err());
        assert_eq!(
            call("remove", json!(["firefox-container-3"])),
            Ok(Outcome::Remove(container(3, "Home")))
        );
    }

    #[test]
    fn identities_move_to_a_position_among_the_others() {
        assert_eq!(
            call("move", json!(["firefox-container-3", 0])),
            Ok(Outcome::Move {
                ids: vec![3],
                position: Some(0)
            })
        );
        assert_eq!(
            call("move", json!([["firefox-container-4", "firefox-container-1"], -1])),
            Ok(Outcome::Move {
                ids: vec![4, 1],
                position: None
            })
        );
        assert!(call("move", json!(["firefox-container-3", 3])).is_err());
        assert!(call("move", json!(["firefox-container-3", -2])).is_err());
        assert!(call("move", json!([["firefox-container-3", "firefox-container-3"], 0])).is_err());
        assert!(call("move", json!(["firefox-container-3"])).is_err());
    }

    #[test]
    fn supported_colors_and_icons_match_the_accepted_values() {
        assert_eq!(
            call("getSupportedColors", json!([])),
            Ok(Outcome::Result(json!([
                "blue",
                "turquoise",
                "green",
                "yellow",
                "orange",
                "red",
                "pink",
                "purple",
                "toolbar",
            ])))
        );
        assert_eq!(
            call("getSupportedIcons", json!([])),
            Ok(Outcome::Result(json!([
                "fingerprint",
                "briefcase",
                "dollar",
                "cart",
                "circle",
                "gift",
                "vacation",
                "food",
                "fruit",
                "pet",
                "tree",
                "chill",
                "fence",
            ])))
        );
        assert_eq!(
            call("getSupportedColors", json!([1])),
            Err("Wrong number of arguments".to_owned())
        );
        assert_eq!(
            call("getSupportedIcons", json!([1])),
            Err("Wrong number of arguments".to_owned())
        );
    }
}
