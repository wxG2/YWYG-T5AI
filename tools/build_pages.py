"""Build only the public workshop. Run from the repo root with a fresh dist/pages."""
from pathlib import Path
import json
import re
import shutil

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'host/bead_workshop'
OUTPUT = ROOT / 'dist/pages'
REPO = 'https://github.com/wxG2/YWYG-T5AI'


def build():
    translations = json.loads(Path(__file__).with_name('workshop.en.json').read_text(encoding='utf8'))
    phrases = re.compile('|'.join(map(re.escape, sorted(translations, key=len, reverse=True))))
    OUTPUT.mkdir(parents=True, exist_ok=False)
    for lang, target, switch in [('en', OUTPUT, 'zh/'), ('zh-CN', OUTPUT / 'zh', '../')]:
        target.mkdir(exist_ok=True)
        assets = target / 'studio-assets'
        assets.mkdir()
        for name in ('bead-sample.png', 'bead-sample.webp', 'studio.css', 'icons.svg'):
            shutil.copyfile(ROOT / 'host/studio' / name, assets / name)
        for name in ('favicon.png', 'style.css', 'palettes.json', 'beadcolors-MIT.txt',
                     'pattern.mjs', 'convert-worker.mjs'):
            shutil.copyfile(SOURCE / name, target / name)
        for name in ('index.html', 'palette-credits.html', 'workshop.mjs', 'render.mjs'):
            text = (SOURCE / name).read_text(encoding='utf8').replace('/studio-assets/', './studio-assets/')
            if name.endswith('.html'):
                text = text.replace('/bead-workshop/', './').replace('/photo-to-world/', REPO)
                text = text.replace('<html lang="zh-CN">', f'<html lang="{lang}" data-static>')
                text = text.replace('角色工作室', 'GitHub').replace('#camera', '#spark')
                text = text.replace('<select id="character">', '<select id="character" hidden>')
                text = text.replace('<details class="source-details">', '<details class="source-details" hidden>')
                text = text.replace('从一张图片或一个角色开始', '图片仅在浏览器内处理')
                other = '简体中文' if lang == 'en' else 'English'
                text = re.sub(r'<a href="./" aria-current="page">.*?</a>',
                              f'<a href="{switch}">{other}</a>', text)
            if lang == 'en':
                text = phrases.sub(lambda m: translations[m[0]], text)
            (target / name).write_text(text, encoding='utf8')


if __name__ == '__main__':
    build()
