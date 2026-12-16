// PokiNative: button prompts that follow the letters printed on the controller (TOTK_PAD_PROMPTS, pad_prompts in pokinative.ini).
//
// The game draws its A, B, X and Y prompts from textures named icon_key_a_..., icon_key_b_... in the image sheet of
// each UI archive (SARC). A layout (FLYT) names the textures it uses in its txl1 list and an animation (FLAN) the ones
// it switches between in its pai1 list; the panes refer to them by index. Swapping a<->b and x<->y in those name lists
// makes every prompt show the other letter, while the image sheet and everything else stay as they are.
// No allocation, no globals: data_patch.c calls it on archives the game unpacks or reads, tests/test_pad_prompts.py
// on its own.
#pragma once
#include <stdint.h>

enum { PAD_PROMPTS_AUTO, PAD_PROMPTS_NINTENDO, PAD_PROMPTS_XBOX };

// "auto", "nintendo" or "xbox" (any case); anything else is auto.
int pad_prompts_style(const char *value);

// 1 when the prompts should show the other letters. style PAD_PROMPTS_*; layout the gamepad layout in effect
// (PAD_LAYOUT_NINTENDO 0 or PAD_LAYOUT_XBOX 1, input_map.h); a_label the printed label (input.h PAD_LABEL_*, 0 for
// none or unknown) of the button that presses the game's A in that layout: east with the Nintendo layout, south with
// the Xbox one. auto swaps when that button is labelled B (an Xbox-style pad with the Nintendo layout, or a
// Switch-style pad with the Xbox layout); xbox shows the letters an Xbox-style pad has where the layout puts them;
// nintendo keeps the game's own.
int pad_prompts_swap(int style, int layout, int a_label);

// Swaps (apply 1) or counts (apply 0) the prompt texture names in every layout and animation of the SARC archive at b
// (n bytes), nested archives included. Returns the number of names, 0 for an archive without them, or -1 when
// anything in it does not parse; then nothing was changed. Names are only touched in the parsed name lists, by exact
// prefix. name (cap bytes, may be NULL) gets the path of the archive's first layout, "" without one.
int pad_prompts_rename(uint8_t *b, uint64_t n, int apply, char *name, int cap);
