export const MODES = [
  { bit: 1, id: 'ffa', label: 'FFA', name: 'Free-for-all' },
  { bit: 2, id: 'tdm', label: 'TDM', name: 'Team Deathmatch' },
  { bit: 4, id: 'dom', label: 'DOM', name: 'Domination' },
  { bit: 8, id: 'esc', label: 'ESC', name: 'Escort' },
  { bit: 16, id: 'zone', label: 'ZONE', name: 'Zone / Hot Shot' },
  { bit: 32, id: 'cap', label: 'CAP', name: 'Capture / CTF' },
  { bit: 64, id: 'obj', label: 'OBJ', name: 'Objective (S&D / Sabotage)' },
];

export const TEAMS = [
  { id: 0, label: 'Either', colour: 0x5fd39a },
  { id: 1, label: 'Alpha', colour: 0x4ba3ff },
  { id: 2, label: 'Bravo', colour: 0xff8a3d },
];

export const OBJECTIVE_KINDS = [
  { id: 'dom_a', label: 'Domination A', radius: 4 },
  { id: 'dom_b', label: 'Domination B', radius: 4 },
  { id: 'dom_c', label: 'Domination C', radius: 4 },
  { id: 'zone', label: 'Zone / Hot Shot area', radius: 6 },
  { id: 'escort_start', label: 'Escort: payload start', radius: 2 },
  { id: 'escort_checkpoint', label: 'Escort: checkpoint', radius: 3 },
  { id: 'escort_end', label: 'Escort: payload end', radius: 2 },
  { id: 'flag_alpha', label: 'Capture: Alpha flag', radius: 2 },
  { id: 'flag_bravo', label: 'Capture: Bravo flag', radius: 2 },
  { id: 'bomb_site', label: 'Bomb site', radius: 3 },
];

export const VOLUME_KINDS = [
  { id: 'kill', label: 'Kill volume', colour: 0xe2363f },
  { id: 'oob', label: 'Out of bounds', colour: 0xf0b34a },
  { id: 'water', label: 'Water', colour: 0x4ba3ff },
];

export function modeLabels(bits) {
  return MODES.filter((m) => bits & m.bit).map((m) => m.label);
}
