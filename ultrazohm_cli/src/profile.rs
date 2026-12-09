use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::{collections::BTreeMap, path::Path};

/// Runtime preferences; independent of firmware signal IDs.
#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ProfileSettings {
    pub schema_version: u32,
    pub name: String,
    pub sample_period_us: f64,
    #[serde(default)]
    pub initial_channels: BTreeMap<u32, String>,
}
impl ProfileSettings {
    pub fn validate(&self) -> Result<()> {
        ensure!(
            self.schema_version == 1,
            "unsupported profile schema_version"
        );
        ensure!(
            self.sample_period_us.is_finite() && self.sample_period_us > 0.0,
            "sample_period_us must be positive and finite"
        );
        Ok(())
    }
    /// Carry runtime choices into a new firmware mapping, reporting dropped assignments.
    pub fn remap(&self, mapping: &ChannelMapping) -> Result<(Self, Vec<String>)> {
        self.validate()?;
        let mut selected = std::collections::BTreeMap::new();
        let mut removed = Vec::new();
        let mut displaced = Vec::new();
        for (channel, name) in &self.initial_channels {
            let canonical = if mapping.observables.contains_key(name) {
                name.clone()
            } else {
                format!("JSO_{name}")
            };
            if *channel > 0
                && (*channel as usize) <= mapping.channels
                && mapping.observables.contains_key(&canonical)
            {
                selected.insert(*channel, canonical);
            } else if mapping.observables.contains_key(&canonical) {
                displaced.push((name.clone(), canonical));
            } else {
                removed.push(name.clone());
            }
        }
        for (original, name) in displaced {
            let free = (1..=mapping.channels as u32).find(|slot| !selected.contains_key(slot));
            if !selected.values().any(|existing| existing == &name)
                && let Some(slot) = free
            {
                selected.insert(slot, name);
                continue;
            }
            removed.push(original);
        }
        if selected.is_empty()
            && !self.initial_channels.is_empty()
            && mapping.observables.contains_key("JSO_ZEROVALUE")
        {
            selected.insert(1, "JSO_ZEROVALUE".into());
        }
        let settings = ProfileSettings {
            schema_version: 1,
            name: self.name.clone(),
            sample_period_us: self.sample_period_us,
            initial_channels: selected,
        };
        settings.validate()?;
        Ok((settings, removed))
    }

    pub fn load(path: Option<&Path>) -> Result<Self> {
        let text = match path {
            Some(p) => std::fs::read_to_string(p)
                .with_context(|| format!("reading profile {}", p.display()))?,
            None => include_str!("../profiles/standard.json").to_owned(),
        };
        let settings: Self = serde_json::from_str(&text)
            .context("invalid runtime profile (use --channel-mapping for firmware IDs)")?;
        ensure!(
            settings.schema_version == 1,
            "unsupported profile schema_version"
        );
        settings.validate()?;
        Ok(settings)
    }

    /// Adapt only built-in defaults. Explicit profiles remain strict.
    pub fn for_mapping(path: Option<&Path>, mapping: &ChannelMapping) -> Result<Self> {
        let mut settings = Self::load(path)?;
        if path.is_none() {
            settings.initial_channels.retain(|channel, name| {
                let keep = (1..=mapping.channels as u32).contains(channel)
                    && (mapping.observables.contains_key(name)
                        || mapping.observables.contains_key(&format!("JSO_{name}")));
                if !keep {
                    eprintln!("Default channel {channel} skipped: {name} is absent from this firmware mapping");
                }
                keep
            });
        }
        Ok(settings)
    }
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Repository {
    pub name: String,
    pub commit: String,
}

/// Two-bit platform-state field and its user-facing names, supplied by firmware mapping.
#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct PlatformStateMapping {
    pub mask: u32,
    pub shift: u32,
    pub values: BTreeMap<u32, String>,
}
impl PlatformStateMapping {
    pub fn validate(&self) -> Result<()> {
        ensure!(self.shift <= 30, "platform_state.shift must be 0..30");
        ensure!(
            self.mask == (3_u32 << self.shift),
            "platform_state.mask must select two bits at shift"
        );
        ensure!(
            self.values.len() == 4
                && (0..4).all(|code| self
                    .values
                    .get(&code)
                    .is_some_and(|name| !name.trim().is_empty())),
            "platform_state.values must name codes 0, 1, 2, and 3"
        );
        Ok(())
    }
    pub fn decode(&self, status: u32) -> Option<&str> {
        self.values
            .get(&((status & self.mask).checked_shr(self.shift)?))
            .map(String::as_str)
    }
}

fn validate_state_mapping(legacy: bool, state: &Option<PlatformStateMapping>) -> Result<()> {
    ensure!(
        legacy == state.is_none(),
        "legacy mappings must omit platform_state; modern mappings require it"
    );
    if let Some(state) = state {
        state.validate()?;
    }
    Ok(())
}

/// Firmware wire geometry, names and IDs. Provenance is descriptive, not device readback.
#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ChannelMapping {
    pub api_version: u32,
    pub name: String,
    pub repository: Repository,
    pub channels: usize,
    pub samples_per_packet: usize,
    pub observables: BTreeMap<String, u32>,
    pub slow_signals: BTreeMap<String, u32>,
    pub variables: BTreeMap<String, u32>,
    pub commands: BTreeMap<String, u32>,
    /// Header presentation metadata, also exposed through the service profile/catalog.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub javascope: Option<JavascopeMetadata>,
    #[serde(default)]
    pub legacy_javascope_header: bool,
    pub platform_state: Option<PlatformStateMapping>,
}
impl ChannelMapping {
    pub fn load(path: Option<&Path>) -> Result<Self> {
        Self::load_repository(path, None)
    }
    pub fn load_repository(path: Option<&Path>, repo: Option<&Path>) -> Result<Self> {
        ensure!(
            path.is_none() || repo.is_none(),
            "choose --repo or --channel-mapping, not both"
        );
        let Some(path) = path else {
            let root = crate::vitis::repository(repo).context(
                "generating firmware mapping requires a checkout; run from the repository or pass --channel-mapping with header-generated JSON",
            )?;
            return crate::header_mapping::generate(&root);
        };
        let text = std::fs::read_to_string(path)
            .with_context(|| format!("reading channel mapping {}", path.display()))?;
        let mapping: Self =
            serde_json::from_str(&text).context("invalid firmware channel mapping")?;
        validate_state_mapping(mapping.legacy_javascope_header, &mapping.platform_state)?;
        mapping.validate_javascope()?;
        Ok(mapping)
    }

    fn validate_javascope(&self) -> Result<()> {
        if let Some(metadata) = &self.javascope {
            metadata.validate(&self.commands, &self.variables, &self.slow_signals)?;
        }
        Ok(())
    }
}

pub(crate) const SEND_FIELD_COMMAND: &str = "Set_Send_Field_";
pub(crate) const USER_BUTTON_COMMAND: &str = "My_Button_";
/// IDs of the standard 20 send fields, the only variable IDs older versions accepted.
const CLASSIC_SEND_FIELD_IDS: std::ops::RangeInclusive<u32> = 4..=23;
/// Channel n is selected with command ID 200 + n (JS_SELECT_CHANNEL_FIRST_ID is 201).
const SELECT_CHANNEL_BASE_ID: u32 = 200;

/// Slot number of a `<prefix>N` command, for canonical decimal N >= 1 only.
fn numbered_slot(name: &str, prefix: &str) -> Option<u32> {
    let slot: u32 = name.strip_prefix(prefix)?.parse().ok()?;
    (slot >= 1 && name.len() == prefix.len() + slot.to_string().len()).then_some(slot)
}

fn numbered_slots(
    commands: &BTreeMap<String, u32>,
    prefix: &str,
) -> std::collections::BTreeSet<u32> {
    commands
        .keys()
        .filter_map(|name| numbered_slot(name, prefix))
        .collect()
}

/// How many send fields or user buttons the firmware command enum defines: its
/// `<prefix>1..=<prefix>N` entries. Slots are addressed by number, so a gap in
/// the numbering is an error rather than a shorter list.
pub(crate) fn numbered_commands(commands: &BTreeMap<String, u32>, prefix: &str) -> Result<usize> {
    let slots = numbered_slots(commands, prefix);
    if let Some(missing) = (1..=slots.len() as u32).find(|slot| !slots.contains(slot)) {
        anyhow::bail!(
            "{prefix}N commands must be numbered consecutively from 1; {prefix}{missing} is missing"
        );
    }
    Ok(slots.len())
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum SlowSignalType {
    Float32,
    Uint32,
}

impl SlowSignalType {
    pub fn from_identifier(name: &str) -> Self {
        // JavaScope interprets FLOAT_ entries as float bits; all others as unsigned words.
        if name.contains("FLOAT_") {
            Self::Float32
        } else {
            Self::Uint32
        }
    }
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct SendField {
    pub slot: u32,
    pub command: String,
    pub label: String,
    pub unit: Option<String>,
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct UserButton {
    pub slot: u32,
    pub command: String,
    pub label: Option<String>,
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ReceiveField {
    pub slot: u32,
    pub label: Option<String>,
    pub unit: Option<String>,
    pub signal: Option<String>,
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct JavascopeMetadata {
    pub send_fields: Vec<SendField>,
    pub buttons: Vec<UserButton>,
    pub receive_fields: Vec<ReceiveField>,
    /// JavaScope ignores a historical 21st display entry; retain it without creating a field.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub unused_slow_data_display: Vec<String>,
    pub slow_signal_types: BTreeMap<String, SlowSignalType>,
}

impl JavascopeMetadata {
    fn validate(
        &self,
        commands: &BTreeMap<String, u32>,
        variables: &BTreeMap<String, u32>,
        slow_signals: &BTreeMap<String, u32>,
    ) -> Result<()> {
        // The command enum defines how many send fields and buttons exist
        // (20 and 8 in the standard firmware); receive fields are always 20.
        let send_fields = numbered_commands(commands, SEND_FIELD_COMMAND)?;
        let buttons = numbered_commands(commands, USER_BUTTON_COMMAND)?;
        ensure!(
            self.send_fields.len() == send_fields
                && self.receive_fields.len() == 20
                && self.buttons.len() == buttons,
            "javascope requires {send_fields} send fields and {buttons} buttons (one per \
             {SEND_FIELD_COMMAND}N/{USER_BUTTON_COMMAND}N command) and 20 receive fields; \
             found {}, {} and {}",
            self.send_fields.len(),
            self.buttons.len(),
            self.receive_fields.len()
        );
        for (i, field) in self.send_fields.iter().enumerate() {
            ensure!(
                field.slot == i as u32 + 1
                    && field.command == format!("{SEND_FIELD_COMMAND}{}", field.slot),
                "invalid javascope send-field slot/command"
            );
            ensure!(
                commands.contains_key(&field.command)
                    && commands.get(&field.command) == variables.get(&field.label),
                "javascope send-field label {:?} does not match variables",
                field.label
            );
        }
        for (i, button) in self.buttons.iter().enumerate() {
            ensure!(
                button.slot == i as u32 + 1
                    && button.command == format!("{USER_BUTTON_COMMAND}{}", button.slot)
                    && commands.contains_key(&button.command),
                "invalid javascope button slot/command"
            );
        }
        for (i, field) in self.receive_fields.iter().enumerate() {
            ensure!(
                field.slot == i as u32 + 1,
                "invalid javascope receive-field slot"
            );
        }
        ensure!(
            self.unused_slow_data_display.len() <= 1,
            "at most one unused slow display entry is supported"
        );
        for signal in self
            .receive_fields
            .iter()
            .filter_map(|field| field.signal.as_ref())
            .chain(self.unused_slow_data_display.iter())
        {
            ensure!(
                slow_signals.contains_key(signal),
                "unknown javascope receive signal {signal}"
            );
        }
        ensure!(
            self.slow_signal_types.len() == slow_signals.len()
                && slow_signals
                    .keys()
                    .all(|name| self.slow_signal_types.get(name)
                        == Some(&SlowSignalType::from_identifier(name))),
            "javascope slow_signal_types must match slow_signals and JavaScope type conventions"
        );
        Ok(())
    }
}

/// Validated combination used internally and saved in run metadata.
#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Profile {
    pub api_version: u32,
    pub channel_mapping_name: String,
    pub repository: Repository,
    pub initial_channels: BTreeMap<u32, String>,
    pub name: String,
    pub channels: usize,
    pub samples_per_packet: usize,
    pub sample_period_us: f64,
    pub observables: BTreeMap<String, u32>,
    pub slow_signals: BTreeMap<String, u32>,
    pub variables: BTreeMap<String, u32>,
    pub commands: BTreeMap<String, u32>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub javascope: Option<JavascopeMetadata>,
    #[serde(default)]
    pub legacy_javascope_header: bool,
    pub platform_state: Option<PlatformStateMapping>,
}
impl Profile {
    /// Reuse the runtime-profile rules for firmware session replacement.
    pub fn remap(&self, mapping: ChannelMapping) -> Result<(Self, Vec<String>)> {
        let settings = ProfileSettings {
            schema_version: 1,
            name: self.name.clone(),
            sample_period_us: self.sample_period_us,
            initial_channels: self.initial_channels.clone(),
        };
        let (settings, removed) = settings.remap(&mapping)?;
        Ok((Self::from_mapping(settings, mapping)?, removed))
    }

    pub fn load(path: Option<&Path>) -> Result<Self> {
        Self::load_files(path, None)
    }
    pub fn load_files(profile: Option<&Path>, mapping: Option<&Path>) -> Result<Self> {
        Self::load_repository(profile, mapping, None)
    }
    pub fn load_repository(
        profile: Option<&Path>,
        mapping: Option<&Path>,
        repo: Option<&Path>,
    ) -> Result<Self> {
        let mapping = ChannelMapping::load_repository(mapping, repo)?;
        let selected = crate::preferences::selected_profile(profile, repo)?;
        let settings = ProfileSettings::for_mapping(selected.as_deref(), &mapping)?;
        Self::from_mapping(settings, mapping)
    }
    pub fn from_mapping(settings: ProfileSettings, mapping: ChannelMapping) -> Result<Self> {
        mapping.validate_javascope()?;
        let p = Self {
            api_version: mapping.api_version,
            name: settings.name,
            channel_mapping_name: mapping.name,
            repository: mapping.repository,
            initial_channels: settings.initial_channels,
            channels: mapping.channels,
            samples_per_packet: mapping.samples_per_packet,
            sample_period_us: settings.sample_period_us,
            observables: mapping.observables,
            slow_signals: mapping.slow_signals,
            variables: mapping.variables,
            commands: mapping.commands,
            javascope: mapping.javascope,
            legacy_javascope_header: mapping.legacy_javascope_header,
            platform_state: mapping.platform_state,
        };
        p.validate()?;
        Ok(p)
    }
    pub fn validate(&self) -> Result<()> {
        validate_state_mapping(self.legacy_javascope_header, &self.platform_state)?;
        // Every connected session must be able to stop the device, including
        // cleanup after failed acquisition or firmware operations.
        self.command("Stop")
            .context("firmware mapping lacks mandatory lifecycle command")?;
        if let Some(metadata) = &self.javascope {
            metadata.validate(&self.commands, &self.variables, &self.slow_signals)?;
        }
        ensure!(
            self.api_version == 1 && (1..=crate::protocol::MAX_CHANNELS).contains(&self.channels),
            "requires v1 profile and 1..{} firmware channels",
            crate::protocol::MAX_CHANNELS
        );
        ensure!(
            (1..=4096).contains(&self.samples_per_packet),
            "samples_per_packet must be 1..4096"
        );
        ensure!(
            self.sample_period_us.is_finite() && self.sample_period_us > 0.0,
            "invalid sample period"
        );
        ensure!(
            !self.slow_signals.is_empty() && self.slow_signals.len() <= 65536,
            "invalid slow signal table"
        );
        let mut ids: Vec<_> = self.slow_signals.values().copied().collect();
        ids.sort_unstable();
        ensure!(
            ids == (0..ids.len() as u32).collect::<Vec<_>>(),
            "slow IDs must be contiguous from zero"
        );
        // Writable variables are send fields: the classic IDs 4..23, plus any
        // further Set_Send_Field_N command this firmware defines.
        let send_field_ids: std::collections::BTreeSet<u32> = self
            .commands
            .iter()
            .filter(|(name, _)| numbered_slot(name, SEND_FIELD_COMMAND).is_some())
            .map(|(_, &id)| id)
            .collect();
        ensure!(
            self.variables
                .values()
                .all(|id| CLASSIC_SEND_FIELD_IDS.contains(id) || send_field_ids.contains(id)),
            "variable IDs must be send fields: 4..23 or the ID of a {SEND_FIELD_COMMAND}N command"
        );
        // IDs 201..200+channels select observables; no command may alias them.
        let selection = SELECT_CHANNEL_BASE_ID + 1..=SELECT_CHANNEL_BASE_ID + self.channels as u32;
        ensure!(
            self.commands.values().all(|id| !selection.contains(id)),
            "command IDs must not overlap the channel-selection IDs {}..{}",
            selection.start(),
            selection.end()
        );
        ensure!(
            self.observables.values().all(|&id| id < 16777216),
            "observable ID not exactly representable as float32"
        );
        ensure!(
            !self.repository.name.trim().is_empty() && !self.repository.commit.trim().is_empty(),
            "mapping repository name and commit must not be empty"
        );
        for (&channel, name) in &self.initial_channels {
            self.observable(name, channel)
                .with_context(|| format!("invalid initial channel {channel}"))?;
        }
        Ok(())
    }
    /// Resolve columns once for live queries and recording; callers decide whether empty is allowed.
    pub(crate) fn selected_columns(
        &self,
        selections: &serde_json::Value,
    ) -> Result<Vec<(usize, String)>> {
        let mut columns = Vec::new();
        let mut seen = std::collections::BTreeSet::new();
        for channel in 1..=self.channels {
            if let Some(requested) = selections[channel.to_string()].as_str() {
                let (_, value) = self.observable(requested, channel as u32)?;
                let id = value as u32;
                let canonical = if self.observables.contains_key(requested) {
                    requested.to_owned()
                } else {
                    format!("JSO_{requested}")
                };
                ensure!(
                    canonical != "time" && canonical != "status",
                    "observable name {canonical} conflicts with a reserved log column"
                );
                if seen.insert(id) {
                    columns.push((channel - 1, canonical));
                }
            }
        }
        Ok(columns)
    }

    pub(crate) fn slow_names(&self) -> Vec<String> {
        let mut names = vec![String::new(); self.slow_signals.len()];
        for (name, &id) in &self.slow_signals {
            names[id as usize] = name.clone();
        }
        names
    }

    pub fn command(&self, name: &str) -> Result<u32> {
        self.commands
            .get(name)
            .copied()
            .with_context(|| format!("command absent from profile: {name}"))
    }
    pub fn variable(&self, name: &str) -> Result<u32> {
        self.variables
            .get(name)
            .copied()
            .with_context(|| format!("unknown writable variable: {name}"))
    }
    pub fn observable(&self, name: &str, channel: u32) -> Result<(u32, f32)> {
        ensure!(
            (1..=self.channels as u32).contains(&channel),
            "channel must be 1..{}",
            self.channels
        );
        let id = self
            .observables
            .get(name)
            .or_else(|| self.observables.get(&format!("JSO_{name}")))
            .with_context(|| format!("unknown observable: {name}"))?;
        Ok((SELECT_CHANNEL_BASE_ID + channel, *id as f32))
    }
    /// Command ID of user button `number` (1-based). The mapping's My_Button_N
    /// commands define which buttons exist (1..8 in the standard firmware).
    pub fn user_button(&self, number: u32) -> Result<u32> {
        let last = numbered_slots(&self.commands, USER_BUTTON_COMMAND)
            .last()
            .copied();
        let Some(last) = last else {
            anyhow::bail!("this firmware mapping defines no user buttons");
        };
        ensure!((1..=last).contains(&number), "button must be 1..{last}");
        self.command(&format!("{USER_BUTTON_COMMAND}{number}"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn missing_stop_is_rejected_before_creating_a_session() {
        let repo = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
            .parent()
            .unwrap();
        let mut mapping = ChannelMapping::load_repository(None, Some(repo)).unwrap();
        let settings = ProfileSettings::for_mapping(None, &mapping).unwrap();
        mapping.commands.remove("Stop");
        let error = Profile::from_mapping(settings, mapping).unwrap_err();
        assert!(format!("{error:#}").contains("command absent from profile: Stop"));
    }

    #[test]
    fn remapping_preserves_runtime_choices_and_reports_removed_channels() {
        let repo = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
            .parent()
            .unwrap();
        let mapping = ChannelMapping::load_repository(None, Some(repo)).unwrap();
        let settings = ProfileSettings::for_mapping(None, &mapping).unwrap();
        let mut profile = Profile::from_mapping(settings, mapping.clone()).unwrap();
        let name = mapping.observables.keys().next().unwrap().clone();
        profile.sample_period_us = 50.0;
        profile.initial_channels = [
            (1, name.trim_start_matches("JSO_").into()),
            (2, "JSO_missing_test_signal".into()),
            (mapping.channels as u32 + 1, name.clone()),
        ]
        .into();
        let (updated, removed) = profile.remap(mapping).unwrap();
        assert_eq!(updated.sample_period_us, 50.0);
        assert_eq!(updated.initial_channels, [(1, name)].into());
        assert_eq!(removed.len(), 2);
    }

    #[test]
    fn remapping_relocates_surviving_observable_to_free_slot() {
        let repo = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
            .parent()
            .unwrap();
        let mut mapping = ChannelMapping::load_repository(None, Some(repo)).unwrap();
        let name = mapping.observables.keys().next().unwrap().clone();
        mapping.channels = 1;
        let settings = ProfileSettings {
            schema_version: 1,
            name: "test".into(),
            sample_period_us: 100.0,
            initial_channels: [(5, name.clone())].into(),
        };
        let (updated, removed) = settings.remap(&mapping).unwrap();
        assert_eq!(updated.initial_channels, [(1, name)].into());
        assert!(removed.is_empty());
    }

    fn settings() -> ProfileSettings {
        let mut settings = ProfileSettings::load(None).unwrap();
        settings.initial_channels.clear();
        settings
    }

    fn rejected(mapping: &ChannelMapping, expected: &str) {
        let error = Profile::from_mapping(settings(), mapping.clone()).unwrap_err();
        assert!(
            format!("{error:#}").contains(expected),
            "{error:#} lacks {expected:?}"
        );
    }

    #[test]
    fn numbered_commands_count_slots_from_one_and_reject_gaps() {
        let commands = |names: &[&str]| -> BTreeMap<String, u32> {
            names
                .iter()
                .enumerate()
                .map(|(id, name)| (name.to_string(), id as u32))
                .collect()
        };
        let none = commands(&["Stop", "Set_Send_Field_1"]);
        assert_eq!(numbered_commands(&none, USER_BUTTON_COMMAND).unwrap(), 0);
        // Only canonical slot numbers name a button; order in the enum is irrelevant.
        let three = commands(&[
            "My_Button_2",
            "My_Button_1",
            "My_Button_3",
            "My_Button_",
            "My_Button_0",
            "My_Button_01",
            "My_Button_+4",
            "My_Button_x",
        ]);
        assert_eq!(numbered_commands(&three, USER_BUTTON_COMMAND).unwrap(), 3);
        let gap = commands(&["My_Button_1", "My_Button_3"]);
        let error = numbered_commands(&gap, USER_BUTTON_COMMAND).unwrap_err();
        assert!(error.to_string().contains("My_Button_2 is missing"));
    }

    #[test]
    fn variables_must_be_send_fields_of_the_mapping() {
        // A mapping without presentation metadata, as written by older versions.
        let mut mapping = crate::header_mapping::tests::classic_mapping();
        mapping.javascope = None;
        mapping.variables.insert("alias_of_field_20".into(), 23);
        Profile::from_mapping(settings(), mapping.clone()).unwrap();
        mapping.variables.insert("field_21".into(), 33);
        rejected(&mapping, "variable IDs must be send fields");
        mapping.commands.insert("Set_Send_Field_21".into(), 33);
        let profile = Profile::from_mapping(settings(), mapping.clone()).unwrap();
        assert_eq!(profile.variable("field_21").unwrap(), 33);
        // No command may alias an observable selection (201..200+channels).
        mapping.commands.insert("Set_Send_Field_22".into(), 220);
        rejected(&mapping, "channel-selection IDs 201..220");
        mapping.commands.insert("Set_Send_Field_22".into(), 221);
        Profile::from_mapping(settings(), mapping).unwrap();
    }

    #[test]
    fn javascope_metadata_must_describe_every_numbered_command() {
        let mut mapping = crate::header_mapping::tests::classic_mapping();
        let profile = Profile::from_mapping(settings(), mapping.clone()).unwrap();
        assert!(profile.user_button(9).is_err());
        mapping.commands.insert("My_Button_9".into(), 33);
        rejected(&mapping, "javascope requires 20 send fields and 9 buttons");
        let metadata = mapping.javascope.as_mut().unwrap();
        metadata.buttons.push(UserButton {
            slot: 9,
            command: "My_Button_9".into(),
            label: None,
        });
        let profile = Profile::from_mapping(settings(), mapping.clone()).unwrap();
        assert_eq!(profile.user_button(9).unwrap(), 33);
        assert_eq!(
            profile.user_button(10).unwrap_err().to_string(),
            "button must be 1..9"
        );
        mapping.javascope.as_mut().unwrap().send_fields.pop();
        rejected(&mapping, "javascope requires 20 send fields and 9 buttons");
        // A mapping without metadata is not renumbered: existing buttons keep working.
        mapping.javascope = None;
        mapping.commands.remove("My_Button_2");
        let profile = Profile::from_mapping(settings(), mapping.clone()).unwrap();
        assert_eq!(profile.user_button(9).unwrap(), 33);
        assert_eq!(
            profile.user_button(2).unwrap_err().to_string(),
            "command absent from profile: My_Button_2"
        );
        // Without numbered button commands there is nothing to press.
        mapping
            .commands
            .retain(|name, _| !name.starts_with(USER_BUTTON_COMMAND));
        let profile = Profile::from_mapping(settings(), mapping).unwrap();
        assert!(
            profile
                .user_button(1)
                .unwrap_err()
                .to_string()
                .contains("no user buttons")
        );
    }

    #[test]
    fn previously_generated_mapping_files_still_load() {
        let dir = std::env::temp_dir().join(format!("uz-old-mapping-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let classic = crate::header_mapping::tests::classic_mapping();
        let mut json = serde_json::to_value(&classic).unwrap();
        for name in ["with-metadata.json", "without-metadata.json"] {
            let path = dir.join(name);
            std::fs::write(&path, serde_json::to_vec(&json).unwrap()).unwrap();
            let mapping = ChannelMapping::load(Some(&path)).unwrap();
            assert_eq!(mapping.variables, classic.variables);
            let profile = Profile::load_files(None, Some(&path)).unwrap();
            assert_eq!(profile.initial_channels.len(), 20);
            assert_eq!(profile.variable("send_field_20").unwrap(), 23);
            assert_eq!(profile.user_button(8).unwrap(), 31);
            assert!(profile.user_button(9).is_err());
            json.as_object_mut().unwrap().remove("javascope");
        }
        std::fs::remove_dir_all(dir).unwrap();
    }

    fn state_mapping() -> PlatformStateMapping {
        PlatformStateMapping {
            mask: 0xC0000000,
            shift: 30,
            values: [(0, "idle"), (1, "running"), (2, "control"), (3, "error")]
                .into_iter()
                .map(|(k, v)| (k, v.into()))
                .collect(),
        }
    }

    #[test]
    fn legacy_mapping_requires_explicit_marker() {
        assert!(validate_state_mapping(true, &None).is_ok());
        assert!(validate_state_mapping(false, &None).is_err());
        assert!(validate_state_mapping(true, &Some(state_mapping())).is_err());
    }

    #[test]
    fn platform_state_uses_mapping_and_preserves_feedback() {
        let mut mapping = state_mapping();
        for (code, name) in [(0, "idle"), (1, "running"), (2, "control"), (3, "error")] {
            for feedback in [0, 1, 15, 0x3FFF_FFFF] {
                assert_eq!(mapping.decode((code << 30) | feedback), Some(name));
            }
        }
        mapping.values.insert(1, "enabled".into());
        assert_eq!(mapping.decode(0x4000_0001), Some("enabled"));
        mapping.shift = 4;
        mapping.mask = 0x30;
        mapping.validate().unwrap();
        assert_eq!(mapping.decode(0xFFFF_FFDF), Some("enabled"));
    }

    #[test]
    fn rejects_invalid_state_mappings() {
        let original = state_mapping();
        let mut mapping = original.clone();
        mapping.shift = 32;
        assert!(mapping.validate().is_err());
        mapping = original.clone();
        mapping.mask = 1;
        assert!(mapping.validate().is_err());
        mapping = original.clone();
        mapping.values.remove(&3);
        assert!(mapping.validate().is_err());
        mapping = original;
        mapping.values.insert(0, " ".into());
        assert!(mapping.validate().is_err());
    }
}
