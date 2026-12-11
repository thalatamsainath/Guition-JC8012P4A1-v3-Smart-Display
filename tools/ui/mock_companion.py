# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""The real companion app with sample data in place of the upstream services, for tools/ui/make_preview.py.

Usage: python3 tools/ui/mock_companion.py      (serves 127.0.0.1:8088; needs companion/requirements.txt)

Only the network fetches are replaced (Rail Data boards, the Music Assistant browse tree, the camera list), so
the JSON the panel gets still comes from the companion's own shaping code. Times are pinned to 14:24 London to
match the preview's clock.
"""
import functools
import os
import pathlib
import sys
from datetime import datetime
from zoneinfo import ZoneInfo

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "companion"))
os.environ.update({
    "RAILDATA_API_KEY": "sample", "TRAIN_PROVIDER": "raildata", "RTT_STATION_CRS": "PAD",
    "HA_TOKEN": "sample", "MUSIC_BROWSE_ENTITY": "media_player.sample",
    "SCRYPTED_CAMERAS": "front_door=http://127.0.0.1:9/x,garden=http://127.0.0.1:9/x,driveway=http://127.0.0.1:9/x",
    "STATE_DIR": "",
})

import uvicorn  # noqa: E402
from app import main  # noqa: E402
from app.services import rail as rail_mod  # noqa: E402
from app.services import music as music_mod  # noqa: E402

NOW = datetime(2026, 12, 2, 14, 24, tzinfo=ZoneInfo("Europe/London"))
rail_mod.parse_rich_board = functools.partial(rail_mod.parse_rich_board, now_utc=NOW)
rail_mod.parse_train_detail = functools.partial(rail_mod.parse_train_detail, now_utc=NOW)


def calls(*stops):
    return [{"callingPoint": [{"locationName": n, "st": st, "et": et} for n, st, et in stops]}]


BOARDS = {
    "PAD": {
        "locationName": "London Paddington", "crs": "PAD",
        "nrccMessages": [{"Value": "<p>Trains to Oxford may be delayed by up to 10 minutes.</p>"}],
        "trainServices": [
            {"std": "14:30", "etd": "14:33", "operatorCode": "GW", "platform": "9", "length": 9, "serviceID": "s1",
             "origin": [{"locationName": "London Paddington"}], "delayReason": "a late running train ahead",
             "destination": [{"locationName": "Bristol Temple Meads", "via": "via Bath Spa"}],
             "subsequentCallingPoints": calls(("Reading", "14:55", "14:57"), ("Didcot Parkway", "15:10", "15:12"),
                                              ("Swindon", "15:26", "15:28"), ("Chippenham", "15:39", "On time"),
                                              ("Bath Spa", "15:52", "On time"), ("Bristol Temple Meads", "16:05", "On time"))},
            {"std": "14:34", "etd": "On time", "operatorCode": "XR", "platform": "A", "serviceID": "s2",
             "destination": [{"locationName": "Abbey Wood"}]},
            {"std": "14:37", "etd": "On time", "operatorCode": "HX", "platform": "6", "serviceID": "s3",
             "destination": [{"locationName": "Heathrow Terminal 5"}]},
            {"std": "14:42", "etd": "14:51", "operatorCode": "GW", "platform": "11", "serviceID": "s4",
             "destination": [{"locationName": "Oxford"}]},
            {"std": "14:45", "etd": "Cancelled", "isCancelled": True, "operatorCode": "GW", "platform": "",
             "serviceID": "s5", "destination": [{"locationName": "Reading"}], "cancelReason": "a shortage of train crew"},
            {"std": "14:49", "etd": "On time", "operatorCode": "XR", "platform": "B", "serviceID": "s6",
             "destination": [{"locationName": "Shenfield"}]},
            {"std": "14:52", "etd": "On time", "operatorCode": "GW", "platform": "8", "serviceID": "s7",
             "destination": [{"locationName": "Penzance", "via": "via Plymouth"}]},
            {"std": "15:00", "etd": "On time", "operatorCode": "GW", "platform": "2", "serviceID": "s8",
             "destination": [{"locationName": "Cardiff Central"}]},
            {"std": "15:03", "etd": "On time", "operatorCode": "HX", "platform": "7", "serviceID": "s9",
             "destination": [{"locationName": "Heathrow Terminal 5"}]},
        ],
    },
    "GTW": {
        "locationName": "Gatwick Airport", "crs": "GTW",
        "nrccMessages": [{"Value": "<p>Engineering work between Three Bridges and Brighton this weekend.</p>"}],
        "trainServices": [
            {"std": "14:29", "etd": "On time", "operatorCode": "TL", "operator": "Thameslink", "platform": "3",
             "length": 12, "serviceID": "g1", "origin": [{"locationName": "Brighton"}],
             "destination": [{"locationName": "Bedford", "via": "via London Bridge"}],
             "subsequentCallingPoints": calls(("East Croydon", "14:44", "On time"), ("London Bridge", "14:59", "On time"),
                                              ("London Blackfriars", "15:05", "On time"), ("City Thameslink", "15:07", "On time"),
                                              ("Farringdon", "15:10", "On time"), ("St Pancras International", "15:14", "On time"),
                                              ("Luton Airport Parkway", "15:41", "On time"), ("Bedford", "16:08", "On time"))},
            {"std": "14:31", "etd": "On time", "operatorCode": "GX", "operator": "Gatwick Express", "platform": "5",
             "serviceID": "g2", "destination": [{"locationName": "London Victoria"}]},
            {"std": "14:35", "etd": "14:39", "operatorCode": "SN", "operator": "Southern", "platform": "1",
             "serviceID": "g3", "destination": [{"locationName": "Brighton"}]},
            {"std": "14:40", "etd": "On time", "operatorCode": "TL", "operator": "Thameslink", "platform": "4",
             "serviceID": "g4", "destination": [{"locationName": "Cambridge", "via": "via London Bridge"}]},
            {"std": "14:44", "etd": "Cancelled", "isCancelled": True, "operatorCode": "GW", "operator": "GWR",
             "platform": "", "serviceID": "g5", "destination": [{"locationName": "Reading"}],
             "cancelReason": "a fault with the signalling system"},
            {"std": "14:46", "etd": "On time", "operatorCode": "SN", "operator": "Southern", "platform": "6",
             "serviceID": "g6", "destination": [{"locationName": "London Victoria"}]},
            {"std": "14:52", "etd": "On time", "operatorCode": "SN", "operator": "Southern", "platform": "2",
             "serviceID": "g7", "destination": [{"locationName": "Portsmouth Harbour"}]},
            {"std": "15:01", "etd": "On time", "operatorCode": "GX", "operator": "Gatwick Express", "platform": "5",
             "serviceID": "g8", "destination": [{"locationName": "London Victoria"}]},
            {"std": "15:04", "etd": "On time", "operatorCode": "TL", "operator": "Thameslink", "platform": "3",
             "serviceID": "g9", "destination": [{"locationName": "Peterborough"}]},
        ],
    },
}


async def fake_fetch(crs):
    payload = BOARDS.get(crs, {"locationName": main.rail.station_name(crs) or crs, "crs": crs})
    main.rail._raw.put(crs, payload)
    return payload


main.rail._fetch = fake_fetch


def item(title, cls, artist="", expand=False):
    return {"title": title, "media_class": cls, "media_content_id": f"lib://{cls}/{title}",
            "media_content_type": cls, "can_expand": expand, "can_play": True,
            "children_media_class": None, "thumbnail": None, **({"artist": artist} if artist else {})}


PLAYLISTS = [item(t, "playlist", expand=True) for t in
             ("Focus", "Sunday morning", "Dinner jazz", "Late night lo-fi", "Road trip", "Chill", "Workout", "Classics")]
SONGS = [item(f"{a} - {t}", "track") for t, a in (
    ("Weightless", "Marconi Union"), ("Holocene", "Bon Iver"), ("Teardrop", "Massive Attack"),
    ("Nightcall", "Kavinsky"), ("Breathe", "Télépopmusik"), ("Gymnopédie No. 1", "Erik Satie"),
    ("Intro", "The xx"), ("Midnight City", "M83"))]
NODES = {
    "": {"title": "Music", "media_content_id": "", "children": [
        {"title": "Playlists", "media_content_id": "lib://playlists", "media_content_type": "playlists", "can_expand": True},
        {"title": "Tracks", "media_content_id": "lib://tracks", "media_content_type": "tracks", "can_expand": True}]},
    "lib://playlists": {"title": "Playlists", "media_content_id": "lib://playlists", "children": PLAYLISTS},
    "lib://tracks": {"title": "Songs", "media_content_id": "lib://tracks", "children": SONGS},
}


async def fake_node(media_id="", media_type="", sess=None):
    return NODES.get(media_id, {"title": media_id.rsplit("/", 1)[-1], "media_content_id": media_id,
                                "can_play": True, "children": SONGS[:6]})


class _NoSession:
    async def __aenter__(self):
        return None

    async def __aexit__(self, *a):
        return False


main.music._browse_node = fake_node

# Speakers for the Music page's picker and now-playing card, run through the real Music Assistant filters.
def player(eid, name, state, **attrs):
    return {"entity_id": eid, "state": state,
            "attributes": {"friendly_name": name, "mass_player_type": "player", **attrs}}


PLAYER_STATES = [
    player("media_player.living_room_speaker", "Living room speaker", "playing", media_title="Weightless",
           media_artist="Marconi Union", media_album_name="Weightless", media_duration=225, media_position=83,
           media_position_updated_at=NOW.isoformat(), volume_level=0.35, shuffle=False, repeat="off"),
    player("media_player.bedroom_speaker", "Bedroom speaker", "idle"),
    player("media_player.kitchen_speaker", "Kitchen speaker", "idle"),
]
PLAYER_REGISTRY = [{"entity_id": s["entity_id"], "platform": "music_assistant"} for s in PLAYER_STATES]


async def fake_now(entity_id):
    for s in PLAYER_STATES:
        if s["entity_id"] == entity_id:
            return music_mod.now_playing(s, now=NOW)
    raise LookupError(entity_id)


async def fake_players():
    return music_mod.pick_players(PLAYER_REGISTRY, PLAYER_STATES)


main.music.now = fake_now
main.music.players = fake_players
main.music._ws = lambda: type("W", (), {"session": lambda self: _NoSession()})()

if __name__ == "__main__":
    uvicorn.run(main.app, host="127.0.0.1", port=8088, log_level="warning")
