"""inputs_hash(CONFIG): sha1 of what generation reads besides the ROM - the title's config, its recomp_data.json and names.json (readable.py)
and the recompiler's Python sources. generate.py writes it to OUTDIR/.inputs.sha1; sidebyside.generated_stale compares it."""
import hashlib, os


def inputs_hash(config):
    h = hashlib.sha1(open(config, 'rb').read() if config and os.path.exists(config) else b'')
    names = config and os.path.join(os.path.dirname(os.path.abspath(config)), 'names.json')
    if names and os.path.exists(names):
        h.update(b'names.json'); h.update(open(names, 'rb').read())
    data = config and os.path.join(os.path.dirname(os.path.abspath(config)), 'recomp_data.json')
    if data and os.path.exists(data):                 # the 'data' list (recomp_config.py)
        h.update(b'recomp_data.json'); h.update(open(data, 'rb').read())
    here = os.path.dirname(os.path.abspath(__file__))
    for f in sorted(os.listdir(here)):
        if f.endswith('.py'):
            h.update(f.encode()); h.update(open(os.path.join(here, f), 'rb').read())
    return h.hexdigest()
