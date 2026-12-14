"""Paging: the pure page-switch decision, page keys in plan_event, keeping the
active page across a config reload, and the hot-reload parse-error guard."""
from streamdock.control import (
    Config,
    KeyConfig,
    Page,
    bottom_button_defaults,
    load_config,
    plan_event,
    preserve_page_index,
    reload_config,
    resolve_page,
    save_config,
)
from streamdock.layout import DEFAULT_LAYOUT

NAMES = ["main", "media", "dev"]


def key(**kw):
    return KeyConfig(position=0, **kw)


# ---- resolve_page ------------------------------------------------------------
def test_next_advances_and_wraps():
    assert resolve_page(NAMES, 0, "page:next") == 1
    assert resolve_page(NAMES, 2, "page:next") == 0


def test_prev_goes_back_and_wraps():
    assert resolve_page(NAMES, 2, "page:prev") == 1
    assert resolve_page(NAMES, 0, "page:prev") == 2


def test_goto_page_by_name():
    assert resolve_page(NAMES, 0, "page:dev") == 2
    assert resolve_page(NAMES, 2, "page:main") == 0


def test_first_jumps_home_from_anywhere():
    assert resolve_page(NAMES, 2, "page:first") == 0
    assert resolve_page(NAMES, 0, "page:first") == 0


def test_unknown_page_name_is_noop():
    assert resolve_page(NAMES, 0, "page:nope") is None


# ---- bottom hardware buttons -------------------------------------------------
def test_bottom_buttons_default_to_paging():
    defaults = bottom_button_defaults(DEFAULT_LAYOUT)
    assert {p: k.action for p, k in defaults.items()} == {
        15: "page:prev", 16: "page:first", 17: "page:next",
    }


def test_bottom_button_press_pages_without_flash():
    key = bottom_button_defaults(DEFAULT_LAYOUT)[17]
    assert plan_event(False, key, down=True, has_render=False) == (False, ["page"])


def test_non_page_actions_and_empty_deck_are_noops():
    assert resolve_page(NAMES, 0, "sleep") is None
    assert resolve_page(NAMES, 0, None) is None
    assert resolve_page([], 0, "page:next") is None


def test_single_page_next_stays_put():
    assert resolve_page(["main"], 0, "page:next") == 0


# ---- plan_event with page keys --------------------------------------------------
def test_page_key_press_switches_without_flash():
    # no flash: the whole deck re-renders, so no flash/restore over stale faces
    assert plan_event(False, key(action="page:next"), down=True, has_render=True) \
        == (False, ["page"])


def test_page_key_with_command_dispatches_first():
    assert plan_event(False, key(action="page:media", command="say hi"),
                      down=True, has_render=True) == (False, ["dispatch", "page"])


def test_page_key_press_while_asleep_only_wakes():
    assert plan_event(True, key(action="page:next"), down=True, has_render=True) \
        == (False, ["wake"])


def test_app_key_press_flashes_and_dispatches():
    assert plan_event(False, key(app="Terminal"), down=True, has_render=True) \
        == (False, ["flash", "dispatch"])


# ---- preserve_page_index ---------------------------------------------------------
def pages(*names):
    return [Page(name=n) for n in names]


def test_active_page_is_kept_by_name_across_reload():
    assert preserve_page_index(pages("main", "media"), 1, pages("media", "main", "dev")) == 0
    assert preserve_page_index(pages("main", "media"), 1, pages("x", "media")) == 1


def test_vanished_page_falls_back_to_first():
    assert preserve_page_index(pages("main", "media"), 1, pages("main", "dev")) == 0
    assert preserve_page_index(pages("main"), 5, pages("main")) == 0     # bad old index


# ---- hot-reload guard --------------------------------------------------------------
def cfg2():
    return Config(pages=[Page(name="main", keys=[KeyConfig(position=0, label="A")]),
                         Page(name="media")])


def test_reload_returns_new_config_on_valid_file(tmp_path):
    p = tmp_path / "deck.yaml"
    save_config(cfg2(), p)
    old = Config()
    new = reload_config(p, old)
    assert new is not old
    assert [pg.name for pg in new.pages] == ["main", "media"]


def test_parse_error_keeps_the_old_config(tmp_path):
    p = tmp_path / "deck.yaml"
    save_config(cfg2(), p)
    old = load_config(p)
    p.write_text("pages: [ {name: broken\n")         # half-written / torn file
    assert reload_config(p, old) is old
    p.write_text("- just\n- a list\n")                # parses, but wrong root type
    assert reload_config(p, old) is old


def test_missing_file_keeps_the_old_config(tmp_path):
    old = cfg2()
    assert reload_config(tmp_path / "gone.yaml", old) is old


# ---- folders -------------------------------------------------------------------
from streamdock.control import folder_back_target  # noqa: E402

FOLDERS = {"apps", "games"}


def test_page_next_and_prev_on_main_skip_folders():
    names = ["main", "apps", "games"]
    assert resolve_page(names, 0, "page:next", FOLDERS) == 0
    assert resolve_page(names, 0, "page:prev", FOLDERS) == 0


def test_page_next_inside_a_folder_goes_to_a_real_page():
    assert resolve_page(["main", "apps", "two"], 1, "page:next", {"apps"}) == 2
    assert resolve_page(["main", "apps", "two"], 1, "page:prev", {"apps"}) == 0
    assert resolve_page(["main", "apps", "two"], 2, "page:next", {"apps"}) == 0


def _folder_pages():
    return [Page(name="main", keys=[KeyConfig(position=1, action="folder:apps")]),
            Page(name="apps", keys=[KeyConfig(position=2, action="folder:games")]),
            Page(name="games", keys=[KeyConfig(position=1, label="G")])]


def test_back_target_is_the_page_holding_the_folder_key():
    assert folder_back_target(_folder_pages(), "apps") == 0
    assert folder_back_target(_folder_pages(), "games") == 1


def test_back_target_without_holder_is_main():
    pages = _folder_pages()
    pages[1].keys = []
    assert folder_back_target(pages, "games") == 0


def test_back_target_prefers_main_and_ignores_hidden_position_0():
    pages = _folder_pages()
    pages[2].keys.append(KeyConfig(position=3, action="folder:apps"))
    assert folder_back_target(pages, "apps") == 0
    # inside a folder, position 0 is the back key: a folder key there is not on the pad
    pages[1].keys = [KeyConfig(position=0, action="folder:games")]
    assert folder_back_target(pages, "games") == 0


def test_back_target_never_loops_between_folders():
    pages = [Page(name="main"),
             Page(name="a", keys=[KeyConfig(position=1, action="folder:b")]),
             Page(name="b", keys=[KeyConfig(position=1, action="folder:a")])]
    # neither folder is reachable from main: both lead back to main
    assert folder_back_target(pages, "a") == 0
    assert folder_back_target(pages, "b") == 0


def test_folder_key_press_switches_without_flash():
    assert plan_event(False, key(action="folder:apps"), down=True, has_render=True) \
        == (False, ["folder"])
    assert plan_event(False, key(action="folder:apps", command="x"), down=True,
                      has_render=True) == (False, ["dispatch", "folder"])
