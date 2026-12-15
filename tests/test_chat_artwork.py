import unittest
from pathlib import Path

from PIL import Image


class ChatArtworkTest(unittest.TestCase):
    def test_embedded_artwork_fits_chat_area_and_flash_budget(self):
        path = Path(__file__).resolve().parents[1] / "generated/world/chat.png"
        with Image.open(path) as artwork:
            self.assertEqual(artwork.size, (480, 150))
            self.assertLess(path.stat().st_size, 50 * 1024)
            rgba = artwork.convert("RGBA")
            self.assertLess(rgba.getpixel((0, 0))[3], 8)
            self.assertGreater(rgba.getpixel((250, 100))[3], 250)
