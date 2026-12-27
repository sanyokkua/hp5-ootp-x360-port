# XenonRecomp, as the ports use it

[XenonRecomp](https://github.com/hedge-dev/XenonRecomp) by hedge-dev and contributors turns the program of an Xbox 360 game into C++. This is a
copy of it **with our changes**; its licence is MIT (`LICENSE.md`). The work of [Xenia](https://github.com/xenia-canary/xenia-canary) is in it
(`XenonUtils/xex_patcher.*`, `XenonUtils/xbox/`, BSD-3-Clause), and the libraries in `thirdparty/` keep their own licences.

- `XenonRecomp/`: the translator. `XenonUtils/`: reading the program file, and `ppc_context.h`, the header the translated code includes.
- `XenonAnalyse/function.*`: finds where a function ends; it is a part of the translator here, not a program of its own.

`../build_recompiler.sh <out folder>` builds it with the clang of the Command Line Tools, here and on the player's Mac. Its settings (TOML) are
the game's own `games/<id>/recomp.toml` and what `../analyse.py` finds. What each key means stands in the original project's README.
