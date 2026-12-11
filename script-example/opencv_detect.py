"""Example detector for light parts on a dark background."""

import cv2

from deltax_vision import axis_aligned_box, run_detector


def detect(image):
    gray = cv2.cvtColor(image, cv2.COLOR_BGR2GRAY)
    _, mask = cv2.threshold(gray, 0, 255, cv2.THRESH_BINARY | cv2.THRESH_OTSU)
    contours, _ = cv2.findContours(mask, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    parts = []
    for contour in contours:
        if cv2.contourArea(contour) < 100:
            continue
        x, y, width, height = cv2.boundingRect(contour)
        parts.append(axis_aligned_box(1, x + (width - 1) / 2, y + (height - 1) / 2,
                                      width, height))
    return parts


if __name__ == "__main__":
    run_detector(detect)
