"""Compares two pictures of the same size. Usage: compare_images.py REFERENCE OTHER [DIFFERENCE.png]

Prints how many pixels differ by more than 8 of 255 in any colour. Exits with 1 when more than 1% do.
"""
import sys

from PIL import Image, ImageChops

reference, other = (Image.open(path).convert("RGB") for path in sys.argv[1:3])
if reference.size != other.size:
    sys.exit(f"different sizes: {reference.size} and {other.size}")
difference = ImageChops.difference(reference, other)
channels = difference.split()
largest = ImageChops.lighter(ImageChops.lighter(channels[0], channels[1]), channels[2])
histogram = largest.histogram()
total = sum(histogram)
wrong = sum(histogram[9:])
mean = sum(value * count for value, count in enumerate(histogram)) / total
print(f"{100 * wrong / total:.3f}% of pixels differ visibly, average difference {mean:.2f} of 255")
if len(sys.argv) > 3:
    largest.point(lambda value: min(255, value * 8)).save(sys.argv[3])
sys.exit(1 if wrong / total > 0.01 else 0)
