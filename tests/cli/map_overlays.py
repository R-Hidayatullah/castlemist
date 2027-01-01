"""Generate the public map snapshot offline from two sample floors."""
import json
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import gw2_api


def floor(maps):
    region = dict(id=4, name="Region", label_coord=[300, 400], maps=maps)
    return dict(texture_dims=[81920, 114688], regions={"4": region})


ring = [[101, 102], [180, 120], [107, 180], [101, 102]]
area = dict(name="Zone", label_coord=[160, 160], continent_rect=[[100, 100], [200, 200]],
            points_of_interest={"5": dict(type="waypoint", name="Travel", coord=[120, 120])},
            tasks={"7": dict(objective="Help out", coord=[110, 120], bounds=ring, level=4)},
            sectors={"9": dict(name="Sector", coord=[111, 121], bounds=ring)})
instance = dict(area, name="Instance", tasks={}, points_of_interest={})
other = dict(area, name="Desert", label_coord=[999, 0], continent_rect=[[0, 0], [99, 99]],
             sectors={}, tasks={}, points_of_interest={"6": dict(type="waypoint", coord=[51, 56])})
with tempfile.TemporaryDirectory() as folder:
    samples = [floor({"1": instance, "2": area}), floor({"3": other, "4": area})]
    samples[0]["regions"]["4"]["label_coord"] = [155, 155]
    samples[1]["regions"]["4"]["label_coord"] = [20, 30]
    mists = floor({"38": dict(area, id=38, name="Eternal Battlegrounds", tasks={})})
    mists["texture_dims"] = [16384, 16384]
    castle = dict(name="Castle", map_id=38, coord=[125, 155, -1], label_coord=[100, 100], marker="https://example.org/102608.png")
    area["mastery_points"] = [dict(id=99, coord=[117, 123])]
    replies = samples + [mists, [castle, dict(castle, map_id=1102)], [10], [dict(id=10, name="Story")]]
    with patch.object(gw2_api, "fetch", side_effect=replies) as fetch:
        gw2_api.download_overlays(Path(folder), "de")
        assert [call.args for call in fetch.call_args_list] == [
            ("continents/1/floors/1", "de"), ("continents/1/floors/49", "de"),
            ("continents/2/floors/1", "de"), ("wvw/objectives", "de", ["all"]),
            ("maps", "de"), ("maps", "de", [10])]
    data = json.loads((Path(folder) / "map_overlays.json").read_text(encoding="utf-8"))
    assert data["size"] == [81920, 114688]
    assert data["mists"]["size"] == [16384, 16384]
    assert [m for m in data["mists"]["marks"] if m["kind"] == "objective"] == [
        dict(kind="objective", name="Castle", coord=[125, 155], icon=102608, map=38)]
    assert data["names"] == {"10": "Story"}
    assert [m["point"] for m in data["marks"] if m["kind"] == "mastery"] == [99]
    marks = data["marks"]
    assert [m["coord"] for m in marks if m["kind"] == "region"] == [[20, 30]]
    assert [m["coord"] for m in marks if m["kind"] == "map"] == [[160, 160], [49.5, 49.5]]
    samples[1]["regions"]["4"]["label_coord"] = [-20, -10]
    corrected = gw2_api.map_overlays(samples)
    assert [m["coord"] for m in corrected["marks"] if m["kind"] == "region"] == [[49.5, 49.5]]
    assert [m["name"] for m in marks if m["kind"] == "map"] == ["Zone", "Desert"]
    assert [m["coord"] for m in marks if m["kind"] == "waypoint"] == [[120, 120], [51, 56]]
    assert [m["bounds"] for m in marks if m["kind"] == "sector"] == [ring]
    assert [m for m in marks if m["kind"] == "heart"] == [
        dict(kind="heart", name="Help out", coord=[110, 120], bounds=ring, level=4)]
