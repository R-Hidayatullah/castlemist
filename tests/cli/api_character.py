"""Offline API export check. No account or network access needed."""
import importlib.util
import json
from pathlib import Path
import tempfile
from unittest.mock import patch

path = Path(__file__).resolve().parents[2] / "tools/gw2_api.py"
spec = importlib.util.spec_from_file_location("gw2_api", path)
api = importlib.util.module_from_spec(spec)
spec.loader.exec_module(api)

with tempfile.TemporaryDirectory() as folder:
    output = Path(folder) / "character.json"
    core = {"name": "A B", "race": "Human", "gender": "Female", "guild": "private"}
    coat = {"id": 123, "slot": "Coat", "skin": 22, "dyes": [11, None, 33, None], "infusions": [81761]}
    tab = {"equipment": [dict(coat, bound_to="private", upgrades=[1])]}
    with patch.object(api, "private_get", side_effect=[core, tab]) as fetch:
        api.export_character("A B", "secret", output)
        assert [call.args[0] for call in fetch.call_args_list] == [
            "characters/A%20B/core", "characters/A%20B/equipmenttabs/active"]
    assert json.loads(output.read_text(encoding="utf-8")) == {
        "name": "A B", "race": "Human", "gender": "Female", "equipment": [coat]}
    with patch.object(api, "build_opener") as opener:
        response = opener.return_value.open.return_value.__enter__.return_value
        response.read.return_value = b'["A B"]'
        assert api.private_get("characters", "secret") == ["A B"]
        request = opener.return_value.open.call_args.args[0]
        assert request.get_header("Authorization") == "Bearer secret"
        assert request.full_url == "https://api.guildwars2.com/v2/characters?v=latest"
