"""Loopback-only frozen MaskablePPO actor. No training stack on the game machine."""
import argparse
import json
import math
from operator import mul
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

ACTIONS = ("LightAttack", "HeavyAttack", "Defend", "Dodge", "Pursue", "Disengage",
           "UseAbility", "GapCloserSkill", "UnblockableAreaSkill")


def select_action(layers, observation):
    """Schema 4, deterministic masked argmax. The value network is unused at inference."""
    legal = [i for i, flag in enumerate(observation[17:]) if i != 6 and flag >= 0.5]
    if not legal:
        return None
    values = observation
    for weights, bias in layers[:-1]:
        values = [math.tanh(sum(map(mul, row, values), offset))
                  for row, offset in zip(weights, bias)]
    weights, bias = layers[-1]
    return max(legal, key=lambda i: sum(map(mul, weights[i], values), bias[i]))


def decide(request, models, actors):
    if not isinstance(request, dict):
        raise ValueError
    rid, seq = request.get("request_id"), request.get("sequence")
    obs, style = request.get("observation"), request.get("style_id", "balanced")
    if (request.get("protocol_version", "1.0") != "1.0" or request.get("schema_version", 4) != 4
            or not isinstance(rid, str) or not 1 <= len(rid) <= 128 or type(seq) is not int or seq < 0
            or not isinstance(obs, list) or len(obs) != 26 or style not in models
            or not all(type(x) in (float, int) and 0 <= x <= 1 for x in obs)):
        raise ValueError
    model = models[style]
    start = time.perf_counter()
    action = select_action(actors[style], list(map(float, obs)))
    elapsed = (time.perf_counter() - start) * 1000
    return dict(protocol_version="1.0", request_id=rid, sequence=seq, schema_version=4,
                style_id=style, model_id=model["model_id"], model_sha256=model["model_sha256"],
                release_id=model["release_id"], actionable=action is not None, action_id=action,
                action_name=ACTIONS[action] if action is not None else None,
                reason="policy_selected" if action is not None else "state_locked",
                inference_milliseconds=elapsed if action is not None else 0.0)


class Handler(BaseHTTPRequestHandler):
    timeout = 2

    def reply(self, data):
        body = json.dumps(data, allow_nan=False).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path != "/health":
            return self.send_error(404)
        self.reply(self.server.health)

    def do_POST(self):
        if self.path != "/v1/boss/policy/decide":
            return self.send_error(404)
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if not 0 < length <= 8192:
                raise ValueError
            data = json.loads(self.rfile.read(length))
            result = decide(data, self.server.health["styles"], self.server.actors)
        except (TypeError, ValueError, RecursionError):
            return self.send_error(422)
        self.reply(result)

    def log_message(self, *args):
        pass  # Avoid per-decision pipe traffic.


if __name__ == "__main__":
    from frozen_actors import ACTORS, STYLES

    parser = argparse.ArgumentParser()
    parser.add_argument("--host", choices=["127.0.0.1"], required=True)
    parser.add_argument("--port", type=int, required=True)
    args = parser.parse_args()
    models = {name: dict(meta, loaded=True, style_id=name) for name, meta in STYLES.items()}
    HTTPServer.allow_reuse_address = False
    with HTTPServer((args.host, args.port), Handler) as server:
        server.actors = ACTORS
        server.health = dict(status="ok", service="aesir-boss-policy-service", protocol_version="1.0",
                             styles=models, **models["balanced"])
        print("Frozen PPO actors ready", flush=True)
        server.serve_forever()
