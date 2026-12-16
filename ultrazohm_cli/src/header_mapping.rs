//! Read the repository's JavaScope header contract without a C compiler or Vitis.
use crate::profile::{
    ChannelMapping, JavascopeMetadata, PlatformStateMapping, Profile, ProfileSettings,
    ReceiveField, Repository, SEND_FIELD_COMMAND, SendField, SlowSignalType, USER_BUTTON_COMMAND,
    UserButton, numbered_commands,
};
use anyhow::{Context, Result, ensure};
use std::{
    collections::BTreeMap,
    fs,
    path::{Path, PathBuf},
    process::Command,
};

pub(crate) const HEADERS: [&str; 5] = [
    "vitis/software/Baremetal/src/include/javascope.h",
    "vitis/software/Baremetal/src/include/javascope_status.h",
    "vitis/software/shared/APU_RPU_shared.h",
    "vitis/software/FreeRTOS/main.h",
    "vitis/software/FreeRTOS/defines.h",
];

// JavaScope's JavascopeHeaderParser strips comments per line, intentionally
// retaining the entries inside the large visualization-config block comment.
fn clean_line(line: &str) -> String {
    let mut line = line.split("//").next().unwrap_or_default().to_owned();
    while let Some(start) = line.find("/*") {
        if let Some(end) = line[start + 2..].find("*/") {
            line.replace_range(start..start + 2 + end + 2, "");
        } else {
            line.truncate(start);
            break;
        }
    }
    line.chars()
        .filter(|c| !c.is_whitespace())
        .collect::<String>()
        .trim_end_matches([',', ';'])
        .to_owned()
}

fn section(text: &str, start: &str, end: &str) -> Result<Vec<String>> {
    let lines: Vec<_> = text.lines().map(clean_line).collect();
    let starts: Vec<_> = lines
        .iter()
        .enumerate()
        .filter(|(_, line)| *line == start)
        .collect();
    let ends: Vec<_> = lines
        .iter()
        .enumerate()
        .filter(|(_, line)| *line == end)
        .collect();
    ensure!(
        starts.len() == 1 && ends.len() == 1,
        "expected exactly one {start} and {end} marker, found {} and {}",
        starts.len(),
        ends.len()
    );
    let (first, last) = (starts[0].0, ends[0].0);
    ensure!(first < last, "{end} precedes {start}");
    Ok(lines[first..last]
        .iter()
        .filter(|s| !s.is_empty())
        .cloned()
        .collect())
}

/// Omitted display sections are allowed; a present section must be unambiguous and complete.
fn display_section(
    text: &str,
    prefix: &str,
    counts: std::ops::RangeInclusive<usize>,
    identifiers: bool,
) -> Result<Option<Vec<String>>> {
    let start = format!("{prefix}_ZEROVALUE=0");
    let end = format!("{prefix}_ENDMARKER");
    if !text
        .lines()
        .map(clean_line)
        .any(|line| line == start || line == end)
    {
        return Ok(None);
    }
    let entries = section(text, &start, &end)?;
    ensure!(
        counts.contains(&(entries.len() - 1)),
        "{prefix} expected {}..={} entries after the zero marker, found {}",
        counts.start(),
        counts.end(),
        entries.len() - 1
    );
    Ok(Some(
        entries
            .into_iter()
            .skip(1)
            .map(|entry| {
                if identifiers {
                    entry.split('=').next().unwrap().to_owned()
                } else {
                    entry.replace("=0", "") // JavaScope COMPACT_TEXT behavior.
                }
            })
            .collect(),
    ))
}

fn slow_display_name(name: &str) -> String {
    name.replace("JSSD_", "")
        .replace("FLOAT_", "")
        .replace("INT_", "")
}

/// `labels` is the send-field section including its zero marker; `buttons` is the
/// number of My_Button_N commands. Unit and button captions must match those counts.
fn javascope_metadata(
    header: &str,
    labels: &[String],
    buttons: usize,
    slow_signals: &BTreeMap<String, u32>,
) -> Result<JavascopeMetadata> {
    let send_fields = labels.len() - 1;
    let send_units = display_section(header, "SND_LABELS", send_fields..=send_fields, false)?;
    let button_labels = display_section(header, "MYBUTTONS_LABELS", buttons..=buttons, false)?;
    let receive_labels = display_section(header, "RCV_FLD", 20..=20, false)?;
    let receive_units = display_section(header, "RCV_LABELS", 20..=20, false)?;
    let display = display_section(header, "SLOWDAT_DISPLAY", 20..=21, true)?;
    let display = display.map(|entries| entries.iter().enumerate().map(|(index, entry)| {
        let normalized = slow_display_name(entry);
        let matches: Vec<_> = slow_signals.keys()
            .filter(|name| slow_display_name(name) == normalized).collect();
        ensure!(matches.len() == 1,
            "SLOWDAT_DISPLAY slot {}: signal {entry:?} has {} matches in JS_SlowData (expected one)",
            index + 1, matches.len());
        Ok((*matches[0]).clone())
    }).collect::<Result<Vec<_>>>()).transpose()?;
    let at =
        |entries: &Option<Vec<String>>, i: usize| entries.as_ref().and_then(|v| v.get(i)).cloned();
    Ok(JavascopeMetadata {
        send_fields: labels
            .iter()
            .skip(1)
            .enumerate()
            .map(|(i, label)| SendField {
                slot: i as u32 + 1,
                command: format!("{SEND_FIELD_COMMAND}{}", i + 1),
                label: label.replace("=0", ""),
                unit: at(&send_units, i),
            })
            .collect(),
        buttons: (0..buttons)
            .map(|i| UserButton {
                slot: i as u32 + 1,
                command: format!("{USER_BUTTON_COMMAND}{}", i + 1),
                label: at(&button_labels, i),
            })
            .collect(),
        receive_fields: (0..20)
            .map(|i| ReceiveField {
                slot: i as u32 + 1,
                label: at(&receive_labels, i),
                unit: at(&receive_units, i),
                signal: at(&display, i),
            })
            .collect(),
        unused_slow_data_display: display.unwrap_or_default().into_iter().skip(20).collect(),
        slow_signal_types: slow_signals
            .keys()
            .map(|name| (name.clone(), SlowSignalType::from_identifier(name)))
            .collect(),
    })
}

fn identifier(name: &str) -> bool {
    let mut chars = name.chars();
    chars
        .next()
        .is_some_and(|c| c == '_' || c.is_ascii_alphabetic())
        && chars.all(|c| c == '_' || c.is_ascii_alphanumeric())
}

fn number(expression: &str, definitions: &BTreeMap<String, String>, depth: usize) -> Result<u32> {
    ensure!(
        depth < 32,
        "cyclic or excessively nested constant: {expression}"
    );
    if let Some(value) = definitions.get(expression) {
        return number(value, definitions, depth + 1);
    }
    if let Some(inner) = expression
        .strip_prefix("UINT32_C(")
        .and_then(|s| s.strip_suffix(')'))
    {
        return number(inner, definitions, depth + 1);
    }
    if let Some(inner) = expression
        .strip_prefix('(')
        .and_then(|s| s.strip_suffix(')'))
    {
        return number(inner, definitions, depth + 1);
    }
    let literal = expression.trim_end_matches(['u', 'U', 'l', 'L']);
    let (radix, digits) = if let Some(digits) = literal
        .strip_prefix("0x")
        .or_else(|| literal.strip_prefix("0X"))
    {
        (16, digits)
    } else if literal.len() > 1 && literal.starts_with('0') {
        (8, &literal[1..])
    } else {
        (10, literal)
    };
    u32::from_str_radix(digits, radix).with_context(|| format!(
        "unsupported integer expression {expression:?}; use integer literals, UINT32_C, or named constants"))
}

fn enum_table(text: &str, start: &str, end: &str) -> Result<BTreeMap<String, u32>> {
    let mut result = BTreeMap::new();
    let mut definitions = BTreeMap::new();
    let mut next = 0_u32;
    for entry in section(text, start, end)? {
        let (name, value) = match entry.split_once('=') {
            Some((name, value)) => (name, number(value, &definitions, 0)?),
            None => (entry.as_str(), next),
        };
        ensure!(
            identifier(name),
            "invalid enum entry {entry:?}; use one entry per line"
        );
        ensure!(
            result.insert(name.to_owned(), value).is_none(),
            "duplicate enum name {name}"
        );
        definitions.insert(name.to_owned(), value.to_string());
        next = value.checked_add(1).context("enum value overflow")?;
    }
    Ok(result)
}

fn defines(text: &str) -> Result<BTreeMap<String, String>> {
    let mut result = BTreeMap::new();
    for line in text.lines() {
        let line = line.trim();
        let Some(rest) = line
            .strip_prefix('#')
            .map(str::trim_start)
            .and_then(|s| s.strip_prefix("define"))
        else {
            continue;
        };
        if !rest.starts_with(char::is_whitespace) {
            continue;
        }
        let mut fields = rest.trim().splitn(2, char::is_whitespace);
        let name = fields.next().unwrap_or_default();
        let value = clean_line(fields.next().unwrap_or_default());
        if identifier(name) && !value.is_empty() {
            ensure!(
                result.insert(name.to_owned(), value).is_none(),
                "duplicate definition {name}"
            );
        }
    }
    Ok(result)
}

/// Names, IDs and presentation metadata defined by javascope.h alone.
struct JavascopeHeader {
    observables: BTreeMap<String, u32>,
    slow_signals: BTreeMap<String, u32>,
    commands: BTreeMap<String, u32>,
    variables: BTreeMap<String, u32>,
    javascope: JavascopeMetadata,
}

fn javascope_header(header: &str) -> Result<JavascopeHeader> {
    let observables = enum_table(header, "JSO_ZEROVALUE=0", "JSO_ENDMARKER")?;
    let slow_signals = enum_table(header, "JSSD_ZEROVALUE=0", "JSSD_ENDMARKER")?;
    let commands = enum_table(header, "GUI_BTN_ZEROVALUE=0", "GUI_BTN_ENDMARKER")?;
    // gui_button_mapping defines how many send fields and user buttons exist (20 and 8
    // in the standard firmware). The commented display sections describe exactly those.
    let send_fields = numbered_commands(&commands, SEND_FIELD_COMMAND)?;
    let buttons = numbered_commands(&commands, USER_BUTTON_COMMAND)?;
    let labels = section(header, "SND_FLD_ZEROVALUE=0", "SND_FLD_ENDMARKER")?;
    ensure!(
        labels.len() == send_fields + 1,
        "send-field section must contain the zero marker and {send_fields} labels \
         (one per {SEND_FIELD_COMMAND}N command), found {}",
        labels.len() - 1
    );
    let mut variables = BTreeMap::new();
    for (index, label) in labels.iter().skip(1).enumerate() {
        let name = label.replace("=0", ""); // JavaScope COMPACT_TEXT behavior.
        let command = format!("{SEND_FIELD_COMMAND}{}", index + 1);
        let id = *commands
            .get(&command)
            .with_context(|| format!("missing {command}"))?;
        ensure!(
            !name.is_empty() && variables.insert(name.clone(), id).is_none(),
            "empty or duplicate send-field label {name:?}; variable names must be unique"
        );
    }
    let javascope = javascope_metadata(header, &labels, buttons, &slow_signals)?;
    Ok(JavascopeHeader {
        observables,
        slow_signals,
        commands,
        variables,
        javascope,
    })
}

fn git(root: &Path, args: &[&str]) -> Option<String> {
    let output = Command::new("git")
        .arg("-C")
        .arg(root)
        .args(args)
        .output()
        .ok()?;
    output
        .status
        .success()
        .then(|| String::from_utf8_lossy(&output.stdout).trim().to_owned())
}

pub fn generate(root: &Path) -> Result<ChannelMapping> {
    let texts = HEADERS
        .iter()
        .map(|path| match fs::read_to_string(root.join(path)) {
            Ok(text) => Ok(Some(text)),
            Err(error) if *path == HEADERS[1] && error.kind() == std::io::ErrorKind::NotFound => {
                Ok(None)
            }
            Err(error) => Err(error).with_context(|| format!("reading {path}")),
        })
        .collect::<Result<Vec<_>>>()?;
    let JavascopeHeader {
        observables,
        slow_signals,
        commands,
        variables,
        javascope,
    } = javascope_header(texts[0].as_deref().unwrap())?;
    let platform_state = if let Some(status_header) = &texts[1] {
        let status_defines = defines(status_header)?;
        let mask = number("JAVASCOPE_PLATFORM_STATE_MASK", &status_defines, 0)?;
        let shift = mask.trailing_zeros();
        ensure!(
            shift <= 30 && mask == (3_u32 << shift),
            "platform-state mask must select two adjacent bits"
        );
        let mut values = BTreeMap::new();
        for name in status_defines.keys().filter(|name| {
            name.starts_with("JAVASCOPE_PLATFORM_")
                && name.as_str() != "JAVASCOPE_PLATFORM_STATE_MASK"
        }) {
            let bits = number(name, &status_defines, 0)?;
            ensure!(
                bits & !mask == 0,
                "{name} sets bits outside the platform-state mask"
            );
            let label = name
                .trim_start_matches("JAVASCOPE_PLATFORM_")
                .to_ascii_lowercase();
            ensure!(
                values.insert(bits >> shift, label).is_none(),
                "duplicate platform-state code in {name}"
            );
        }
        let platform_state = PlatformStateMapping {
            mask,
            shift,
            values,
        };
        platform_state.validate()?;
        Some(platform_state)
    } else {
        None
    };
    let mut geometry = BTreeMap::new();
    for text in &texts[2..] {
        for (name, value) in defines(text.as_deref().unwrap())? {
            ensure!(
                geometry.insert(name.clone(), value).is_none(),
                "duplicate definition {name}"
            );
        }
    }
    let mut commit = git(root, &["rev-parse", "HEAD"]).unwrap_or_else(|| "unknown".into());
    let mut status_args = vec!["status", "--porcelain", "--"];
    status_args.extend(HEADERS);
    if git(root, &status_args).is_some_and(|status| !status.is_empty()) {
        commit.push_str("-dirty");
    }
    let mapping = ChannelMapping {
        api_version: 1,
        name: "generated-javascope".into(),
        repository: Repository {
            name: "ultrazohm/ultrazohm_sw".into(),
            commit,
        },
        channels: number("JS_CHANNELS", &geometry, 0)? as usize,
        samples_per_packet: number("NETWORK_SEND_FIELD_SIZE", &geometry, 0)? as usize,
        observables,
        slow_signals,
        variables,
        commands,
        javascope: Some(javascope),
        legacy_javascope_header: platform_state.is_none(),
        platform_state,
    };
    // Validate against the CLI's supported wire contract, without depending on
    // the default runtime profile's selection of user-customizable observables.
    let mut settings = ProfileSettings::load(None)?;
    settings.initial_channels.clear();
    Profile::from_mapping(settings, mapping.clone())?;
    Ok(mapping)
}

pub fn run(repo: Option<&Path>, output: Option<&Path>) -> Result<PathBuf> {
    let root = crate::vitis::repository(repo)?;
    let mapping = generate(&root)?;
    let artifacts = root.join("artifacts");
    let output = output
        .map(Path::to_path_buf)
        .unwrap_or_else(|| artifacts.join("channel_mappings/javascope.json"));
    if std::path::absolute(&output)?.starts_with(&artifacts) {
        crate::artifacts::ensure_ignore_file(&artifacts)
            .with_context(|| format!("initializing {}", artifacts.display()))?;
    }
    let bytes = format!("{}\n", serde_json::to_string_pretty(&mapping)?);
    if let Some(parent) = output.parent().filter(|p| !p.as_os_str().is_empty()) {
        fs::create_dir_all(parent).with_context(|| format!("creating {}", parent.display()))?;
    }
    fs::write(&output, bytes).with_context(|| format!("writing {}", output.display()))?;
    Ok(output)
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    /// Standard firmware header with 20 send fields and 8 buttons (repository state
    /// of commit 117e7396b, before application-specific edits). Content assertions
    /// use this fixture, so they do not depend on the checkout's application header.
    const HEADER: &str = include_str!("../tests/fixtures/javascope_classic.h");
    /// This checkout's header: 32 send fields and 12 user buttons.
    const LIVE_HEADER: &str =
        include_str!("../../vitis/software/Baremetal/src/include/javascope.h");

    fn metadata(header: &str) -> Result<JavascopeMetadata> {
        Ok(javascope_header(header)?.javascope)
    }

    /// Mapping of the standard header with the standard 20-channel geometry, for
    /// tests that must not depend on the checkout's firmware.
    pub(crate) fn classic_mapping() -> ChannelMapping {
        let JavascopeHeader {
            observables,
            slow_signals,
            commands,
            variables,
            javascope,
        } = javascope_header(HEADER).unwrap();
        ChannelMapping {
            api_version: 1,
            name: "classic-javascope".into(),
            repository: Repository {
                name: "ultrazohm/ultrazohm_sw".into(),
                commit: "fixture".into(),
            },
            channels: 20,
            samples_per_packet: 15,
            observables,
            slow_signals,
            variables,
            commands,
            javascope: Some(javascope),
            legacy_javascope_header: true,
            platform_state: None,
        }
    }

    /// The built-in runtime profile on the standard firmware mapping.
    pub(crate) fn classic_profile() -> Profile {
        let mapping = classic_mapping();
        let settings = ProfileSettings::for_mapping(None, &mapping).unwrap();
        Profile::from_mapping(settings, mapping).unwrap()
    }

    fn checkout() -> &'static Path {
        Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap()
    }

    fn command_ids(
        commands: &BTreeMap<String, u32>,
        prefix: &str,
        slots: std::ops::RangeInclusive<u32>,
    ) -> Vec<u32> {
        slots
            .map(|slot| commands[&format!("{prefix}{slot}")])
            .collect()
    }

    #[test]
    fn classic_header_keeps_twenty_send_fields_and_eight_buttons() {
        let parsed = javascope_header(HEADER).unwrap();
        assert_eq!(parsed.javascope.send_fields.len(), 20);
        assert_eq!(parsed.javascope.buttons.len(), 8);
        assert_eq!(parsed.javascope.receive_fields.len(), 20);
        assert_eq!(parsed.variables.len(), 20);
        assert_eq!(
            command_ids(&parsed.commands, "Set_Send_Field_", 1..=20),
            (4..=23).collect::<Vec<_>>()
        );
        assert_eq!(
            command_ids(&parsed.commands, "My_Button_", 1..=8),
            (24..=31).collect::<Vec<_>>()
        );
        assert_eq!(parsed.commands["Error_Reset"], 32);
        assert_eq!(parsed.variables["send_field_1"], 4);
        assert_eq!(parsed.variables["send_field_20"], 23);
        let profile = classic_profile();
        assert_eq!(profile.initial_channels.len(), 20);
        assert_eq!(profile.user_button(8).unwrap(), 31);
        for number in [0, 9] {
            let error = profile.user_button(number).unwrap_err();
            assert_eq!(error.to_string(), "button must be 1..8");
        }
    }

    #[test]
    fn extended_header_derives_send_fields_and_buttons_from_commands() {
        let parsed = javascope_header(LIVE_HEADER).unwrap();
        let commands = &parsed.commands;
        assert_eq!(commands["Enable_System"], 1);
        assert_eq!(commands["Enable_Control"], 2);
        assert_eq!(commands["Stop"], 3);
        assert_eq!(
            command_ids(commands, "Set_Send_Field_", 1..=20),
            (4..=23).collect::<Vec<_>>()
        );
        assert_eq!(
            command_ids(commands, "My_Button_", 1..=8),
            (24..=31).collect::<Vec<_>>()
        );
        assert_eq!(commands["Error_Reset"], 32);
        assert_eq!(
            command_ids(commands, "Set_Send_Field_", 21..=28),
            (33..=40).collect::<Vec<_>>()
        );
        assert_eq!(
            command_ids(commands, "My_Button_", 9..=11),
            (41..=43).collect::<Vec<_>>()
        );
        assert_eq!(commands["Set_Send_Field_29"], 44);
        assert_eq!(commands["Set_Send_Field_30"], 45);
        assert_eq!(commands["Set_Send_Field_31"], 46);
        assert_eq!(commands["Set_Send_Field_32"], 47);
        assert_eq!(commands.len(), 48); // Zero marker, 3 lifecycle, 32 + 11, Error_Reset.

        let data = &parsed.javascope;
        assert_eq!(data.send_fields.len(), 32);
        assert_eq!(data.buttons.len(), 11);
        assert_eq!(data.receive_fields.len(), 20);
        for (index, field) in data.send_fields.iter().enumerate() {
            assert_eq!(field.slot, index as u32 + 1);
            assert_eq!(field.command, format!("Set_Send_Field_{}", index + 1));
            assert_eq!(parsed.variables[&field.label], commands[&field.command]);
        }
        assert_eq!(data.send_fields[6].label, "RL-PM-Enable");
        assert_eq!(data.send_fields[7].label, "RL-No-Jump");
        let labels: Vec<_> = data.send_fields[20..]
            .iter()
            .map(|field| field.label.as_str())
            .collect();
        assert_eq!(
            labels,
            [
                "NN-Layer",
                "NN-Type",
                "NN-Index",
                "NN-Value",
                "NN-Target",
                "DDPG-Noise",
                "PMSM-Run",
                "RL-Seed",
                "RL-Ref-Limit",
                "RL-Explore",
                "RL-Int-Gain",
                "RL-Song-Time"
            ]
        );
        assert_eq!(parsed.variables.len(), 32);
        assert_eq!(parsed.variables["speed_ref_prime_mover"], 4);
        assert_eq!(parsed.variables["NN-Value"], 36);
        assert_eq!(parsed.variables["PMSM-Run"], 39);
        assert_eq!(parsed.variables["RL-Seed"], 40);
        assert_eq!(parsed.variables["RL-Ref-Limit"], 44);
        assert_eq!(parsed.variables["RL-Explore"], 45);
        assert_eq!(parsed.variables["RL-Int-Gain"], 46);
        assert_eq!(parsed.variables["RL-Song-Time"], 47);
        for (index, button) in data.buttons.iter().enumerate() {
            assert_eq!(button.slot, index as u32 + 1);
            assert_eq!(button.command, format!("My_Button_{}", index + 1));
        }
        let labels: Vec<_> = data
            .buttons
            .iter()
            .map(|button| button.label.as_deref().unwrap())
            .collect();
        assert_eq!(
            labels,
            [
                "DUT=CIL",
                "DUT=REAL",
                "iqstepresponse",
                "iqfrequencysweep",
                "Mode=DUTY",
                "PMphaseA",
                "PMphaseB",
                "PMphaseC",
                "rl_real",
                "nn_begin",
                "nn_finish"
            ]
        );
    }

    #[test]
    fn extended_checkout_mapping_addresses_new_slots_through_the_profile() {
        let mapping = generate(checkout()).unwrap();
        assert_eq!(mapping.channels, 40);
        assert!(mapping.legacy_javascope_header && mapping.platform_state.is_none());
        let metadata = mapping.javascope.as_ref().unwrap();
        assert_eq!(
            (metadata.send_fields.len(), metadata.buttons.len()),
            (32, 11)
        );
        // Mapping JSON of the extended layout loads like any other mapping.
        let mapping: ChannelMapping =
            serde_json::from_value(serde_json::to_value(&mapping).unwrap()).unwrap();
        let settings = ProfileSettings::for_mapping(None, &mapping).unwrap();
        let profile = Profile::from_mapping(settings, mapping).unwrap();
        assert_eq!(profile.variable("speed_ref_prime_mover").unwrap(), 4);
        assert_eq!(profile.variable("NN-Value").unwrap(), 36);
        assert_eq!(profile.variable("PMSM-Run").unwrap(), 39);
        assert_eq!(profile.user_button(1).unwrap(), 24);
        assert_eq!(profile.user_button(8).unwrap(), 31);
        assert_eq!(profile.user_button(9).unwrap(), 41);
        assert_eq!(profile.user_button(11).unwrap(), 43);
        for number in [0, 12] {
            let error = profile.user_button(number).unwrap_err();
            assert_eq!(error.to_string(), "button must be 1..11");
        }
        // The channel-selection IDs 201..240 stay clear of every command.
        assert_eq!(profile.observable("JSO_lifecheck", 40).unwrap().0, 240);
        assert!(profile.commands.values().all(|&id| id < 201));
    }

    /// Remove the first `entry` that follows `marker`.
    fn without_entry_after(header: &str, marker: &str, entry: &str) -> String {
        let start = header.find(marker).unwrap() + marker.len();
        let at = header[start..].find(entry).unwrap() + start;
        format!("{}{}", &header[..at], &header[at + entry.len()..])
    }

    #[test]
    fn display_sections_must_match_the_command_counts() {
        let rejected = |header: String, expected: &str| {
            let error = match javascope_header(&header) {
                Ok(_) => panic!("accepted a header that must fail with {expected:?}"),
                Err(error) => error.to_string(),
            };
            assert!(error.contains(expected), "{error:?} lacks {expected:?}");
        };
        for (from, to, expected) in [
            // One label fewer or more than Set_Send_Field_N commands.
            ("RL-Seed,", "", "32 labels"),
            ("RL-Seed,", "RL-Seed,\nextra_field,", "32 labels"),
            ("Set_Send_Field_32,", "", "31 labels"),
            // One caption fewer or more than My_Button_N commands.
            ("nn_finish,", "", "MYBUTTONS_LABELS expected 11..=11"),
            (
                "nn_finish,",
                "nn_finish,\nextra_button,",
                "MYBUTTONS_LABELS expected 11..=11",
            ),
            ("My_Button_11,", "", "MYBUTTONS_LABELS expected 10..=10"),
            // One unit more than send fields.
            (
                "SND_LABELS_ENDMARKER",
                "-,\nSND_LABELS_ENDMARKER",
                "SND_LABELS expected 32..=32",
            ),
            // Slots are addressed by number; a gap is not a shorter list.
            ("Set_Send_Field_25,", "", "Set_Send_Field_25 is missing"),
            ("My_Button_10,", "", "My_Button_10 is missing"),
        ] {
            assert_eq!(LIVE_HEADER.matches(from).count(), 1, "{from}");
            rejected(LIVE_HEADER.replace(from, to), expected);
        }
        rejected(
            without_entry_after(LIVE_HEADER, "SND_LABELS_ZEROVALUE=0,", "-,"),
            "SND_LABELS expected 32..=32",
        );
        // The classic layout is checked the same way, against its own counts.
        rejected(
            HEADER.replace("send_field_20,", ""),
            "20 labels (one per Set_Send_Field_N command), found 19",
        );
        rejected(
            HEADER.replace("My_Button_8,", ""),
            "MYBUTTONS_LABELS expected 7..=7",
        );
    }

    fn without_section(header: &str, prefix: &str) -> String {
        let start = header.find(&format!("{prefix}_ZEROVALUE=0")).unwrap();
        let end_marker = format!("{prefix}_ENDMARKER");
        let end = header[start..].find(&end_marker).unwrap() + start + end_marker.len();
        format!("{}{}", &header[..start], &header[end..])
    }

    #[test]
    fn all_visualization_sections_and_legacy_zero_alias_are_preserved() {
        let data = metadata(HEADER).unwrap();
        assert_eq!(data.send_fields.len(), 20);
        assert_eq!(data.send_fields[0].label, "send_field_1");
        assert_eq!(data.send_fields[0].unit.as_deref(), Some("RPM"));
        assert_eq!(data.send_fields[19].command, "Set_Send_Field_20");
        assert_eq!(data.buttons[7].label.as_deref(), Some("MyButton8"));
        assert_eq!(data.buttons[7].command, "My_Button_8");
        assert_eq!(
            data.receive_fields[0].label.as_deref(),
            Some("receive_field_1")
        );
        assert_eq!(data.receive_fields[0].unit.as_deref(), Some("RPM"));
        assert_eq!(
            data.receive_fields[3].signal.as_deref(),
            Some("JSSD_FLOAT_i_q")
        );
        assert_eq!(
            data.receive_fields[5].signal.as_deref(),
            Some("JSSD_ZEROVALUE")
        );
        assert_eq!(data.unused_slow_data_display, ["JSSD_FLOAT_Error_Code"]);
        assert_eq!(
            data.slow_signal_types["JSSD_ZEROVALUE"],
            SlowSignalType::Uint32
        );
        assert_eq!(
            data.slow_signal_types["JSSD_FLOAT_i_q"],
            SlowSignalType::Float32
        );
    }

    #[test]
    fn custom_text_types_and_display_order_match_javascope() {
        let header = HEADER
            .replace("send_field_1,", "speed reference /* caption */, // note")
            .replace("MyButton1,", "Calibrate motor,")
            .replace("receive_field_1,", "Actual speed,")
            .replace("RPM,", "rad / s,")
            .replace("JSSD_FLOAT_i_q", "JSSD_INT_counter");
        let data = metadata(&header).unwrap();
        assert_eq!(data.send_fields[0].label, "speedreference");
        assert_eq!(data.send_fields[0].unit.as_deref(), Some("rad/s"));
        assert_eq!(data.buttons[0].label.as_deref(), Some("Calibratemotor"));
        assert_eq!(data.receive_fields[0].label.as_deref(), Some("Actualspeed"));
        assert_eq!(
            data.receive_fields[3].signal.as_deref(),
            Some("JSSD_INT_counter")
        );
        assert_eq!(
            data.slow_signal_types["JSSD_INT_counter"],
            SlowSignalType::Uint32
        );
    }

    #[test]
    fn missing_optional_sections_remain_unspecified() {
        let mut header = HEADER.to_owned();
        for prefix in [
            "SND_LABELS",
            "MYBUTTONS_LABELS",
            "RCV_FLD",
            "RCV_LABELS",
            "SLOWDAT_DISPLAY",
        ] {
            header = without_section(&header, prefix);
        }
        let data = metadata(&header).unwrap();
        assert!(data.send_fields.iter().all(|f| f.unit.is_none()));
        assert!(data.buttons.iter().all(|b| b.label.is_none()));
        assert!(
            data.receive_fields
                .iter()
                .all(|f| f.label.is_none() && f.unit.is_none() && f.signal.is_none())
        );
        assert!(data.unused_slow_data_display.is_empty());
    }

    #[test]
    fn bad_display_sections_and_references_are_errors() {
        for (from, to) in [
            ("MyButton8,", ""),
            ("MYBUTTONS_LABELS_ENDMARKER", ""),
            (
                "MYBUTTONS_LABELS_ENDMARKER",
                "MYBUTTONS_LABELS_ENDMARKER\nMYBUTTONS_LABELS_ENDMARKER",
            ),
            (
                "MYBUTTONS_LABELS_ZEROVALUE=0,",
                "MYBUTTONS_LABELS_ZEROVALUE=0,\nMYBUTTONS_LABELS_ZEROVALUE=0,",
            ),
            ("JSSD_FLOAT_ZEROVALUE,", "JSSD_FLOAT_missing,"),
            (
                "SLOWDAT_DISPLAY_ENDMARKER",
                "JSSD_ZEROVALUE,\nSLOWDAT_DISPLAY_ENDMARKER",
            ),
        ] {
            assert!(
                metadata(&HEADER.replace(from, to)).is_err(),
                "accepted {from} -> {to}"
            );
        }
        let ambiguous = HEADER.replace("JSSD_ENDMARKER", "JSSD_INT_i_q,\nJSSD_ENDMARKER");
        assert!(
            metadata(&ambiguous)
                .unwrap_err()
                .to_string()
                .contains("2 matches")
        );
    }

    #[test]
    fn mapping_metadata_reaches_profile_and_old_profiles_still_load() {
        for mapping in [generate(checkout()).unwrap(), classic_mapping()] {
            metadata_reaches_profile_and_old_profiles_still_load(mapping);
        }
    }

    fn metadata_reaches_profile_and_old_profiles_still_load(mapping: ChannelMapping) {
        let json = serde_json::to_value(&mapping).unwrap();
        let decoded: ChannelMapping = serde_json::from_value(json.clone()).unwrap();
        assert_eq!(serde_json::to_value(decoded).unwrap(), json);
        let mut old_json = json.clone();
        old_json.as_object_mut().unwrap().remove("javascope");
        let old: ChannelMapping = serde_json::from_value(old_json.clone()).unwrap();
        assert!(old.javascope.is_none());
        assert_eq!(serde_json::to_value(&old).unwrap(), old_json);
        let mut settings = ProfileSettings::load(None).unwrap();
        settings.initial_channels.clear();
        let old_profile = Profile::from_mapping(settings.clone(), old).unwrap();
        let new_profile = Profile::from_mapping(settings.clone(), mapping).unwrap();
        let old_profile_json = serde_json::to_value(old_profile).unwrap();
        let mut new_profile_json = serde_json::to_value(new_profile).unwrap();
        assert_eq!(new_profile_json["javascope"], json["javascope"]);
        let roundtrip: Profile = serde_json::from_value(new_profile_json.clone()).unwrap();
        roundtrip.validate().unwrap();
        new_profile_json
            .as_object_mut()
            .unwrap()
            .remove("javascope");
        assert_eq!(old_profile_json, new_profile_json);
        let legacy: Profile = serde_json::from_value(old_profile_json).unwrap();
        assert!(legacy.javascope.is_none());
        let mut bad = json;
        bad["javascope"]["receive_fields"][0]["signal"] = "JSSD_missing".into();
        let bad: ChannelMapping = serde_json::from_value(bad).unwrap();
        assert!(Profile::from_mapping(settings, bad).is_err());
    }

    #[test]
    fn sections_match_javascope_comments_and_whitespace() {
        let text = "// start\nSTART = 0, // comment\n name /* units */ ,\nEND;\n";
        assert_eq!(
            section(text, "START=0", "END").unwrap(),
            ["START=0", "name"]
        );
        assert!(section(&(text.to_owned() + text), "START=0", "END").is_err());
        assert!(section(text, "START=0", "MISSING").is_err());
    }
    #[test]
    fn enum_literals_assignments_and_errors() {
        let values = enum_table("ZERO=0,\nA=0x10U,\nB,\nEND", "ZERO=0", "END").unwrap();
        assert_eq!(values["A"], 16);
        assert_eq!(values["B"], 17);
        assert!(enum_table("ZERO=0,\nA=1<<4,\nEND", "ZERO=0", "END").is_err());
        assert!(enum_table("ZERO=0,\nA, B,\nEND", "ZERO=0", "END").is_err());
        let definitions = BTreeMap::from([("A".into(), "B".into()), ("B".into(), "A".into())]);
        assert!(number("A", &definitions, 0).is_err());
        assert_eq!(
            number("UINT32_C(0xC0000000)", &BTreeMap::new(), 0).unwrap(),
            0xC0000000
        );
    }
}
