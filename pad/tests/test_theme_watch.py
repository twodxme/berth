"""Theme-change detection: the signature, and the Runner reacting to it.

Everything uses tmp dirs or a patched signature, never the real Omarchy state.
"""
from test_control import FakeDock

from streamdock import control
from streamdock.control import Config, Page, Runner
from streamdock.theme import theme_signature


def _themes(tmp_path, *names):
    themes = tmp_path / "themes"
    for n in names:
        (themes / n).mkdir(parents=True)
        (themes / n / "colors.toml").write_text('accent="#fff"')
    return themes


def test_signature_changes_with_theme_name(tmp_path):
    state = tmp_path / "theme.name"
    themes = _themes(tmp_path, "a", "b")
    state.write_text("a")
    s1 = theme_signature(state, (themes,))
    state.write_text("b")
    s2 = theme_signature(state, (themes,))
    assert s1 != s2


def test_signature_changes_when_colors_file_is_rewritten(tmp_path):
    import os
    state = tmp_path / "theme.name"
    themes = _themes(tmp_path, "a")
    state.write_text("a")
    s1 = theme_signature(state, (themes,))
    colors = themes / "a" / "colors.toml"
    colors.write_text('accent="#000"')
    os.utime(colors, ns=(1, 1))
    assert theme_signature(state, (themes,)) != s1


def test_signature_survives_missing_theme(tmp_path):
    assert theme_signature(tmp_path / "nope", (tmp_path,)) == ("unreadable",)


def test_signature_unreadable_when_colors_file_missing(tmp_path):
    state = tmp_path / "theme.name"
    state.write_text("ghost")
    assert theme_signature(state, (tmp_path,)) == ("unreadable",)


def _runner(monkeypatch, sigs):
    it = iter(sigs)
    monkeypatch.setattr(control, "theme_signature", lambda: next(it))
    return Runner(Config(pages=[Page()]), verbose=False)


def test_runner_rerenders_on_theme_change(monkeypatch):
    r = _runner(monkeypatch, [("a",), ("b",)])
    dock = FakeDock()
    drawn = []
    monkeypatch.setattr(r, "render_all", lambda sd, full=False: drawn.append(full))
    r._maybe_check_theme(dock, now=1e9, asleep=False)
    assert drawn == [False]          # redrawn through the diff path, no clear_all


def test_runner_ignores_unchanged_theme(monkeypatch):
    r = _runner(monkeypatch, [("a",), ("a",)])
    dock = FakeDock()
    r._maybe_check_theme(dock, now=1e9, asleep=False)
    assert dock.calls == []


def test_runner_polls_at_most_every_reload_interval(monkeypatch):
    r = _runner(monkeypatch, [("a",), ("b",)])     # a third read would raise StopIteration
    dock = FakeDock()
    r._maybe_check_theme(dock, now=1e9, asleep=False)
    dock.calls.clear()
    r._maybe_check_theme(dock, now=1e9 + 0.1, asleep=False)
    assert dock.calls == []


def test_runner_asleep_remembers_signature_without_drawing(monkeypatch):
    r = _runner(monkeypatch, [("a",), ("b",), ("b",)])
    dock = FakeDock()
    r._maybe_check_theme(dock, now=1e9, asleep=True)
    assert dock.calls == []
    r._maybe_check_theme(dock, now=2e9, asleep=False)   # already seen: no redraw on wake
    assert dock.calls == []
