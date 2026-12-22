"""recomp_config.py: a title's recompilation config - games/T/recomp.json, plus the 'data' list in recomp_data.json
beside it (the words the community disassemblies call data, for the ROM round trip: SH3K's alone is half a megabyte,
so it lives in its own file and every file stays a readable size - public_export.py's 2 MB limit)."""
import json
import os

DATA = 'recomp_data.json'


def data_path(config):
    return os.path.join(os.path.dirname(os.path.abspath(config)), DATA)


def load(config):
    """recomp.json with 'data' from recomp_data.json (a 'data' key still in recomp.json is read too)"""
    cfg = json.load(open(config)) if config else {}
    p = config and data_path(config)
    if p and os.path.exists(p):
        cfg['data'] = sorted(set(cfg.get('data', [])) | set(json.load(open(p))))
    return cfg


def save_data(config, words):
    """the 'data' list to recomp_data.json (and out of recomp.json)"""
    json.dump(sorted(set(words)), open(data_path(config), 'w'), indent=1)
    open(data_path(config), 'a').write('\n')
    cfg = json.load(open(config))
    if 'data' in cfg:
        del cfg['data']
        json.dump(cfg, open(config, 'w'), indent=2)
        open(config, 'a').write('\n')
