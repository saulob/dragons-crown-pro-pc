// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

/** What the display cutout and the screen's rounded corners take from each side of the game view, in view pixels. */
final class SafeArea {
    final int left, top, right, bottom;

    SafeArea(int left, int top, int right, int bottom) {
        this.left = Math.max(0, left);
        this.top = Math.max(0, top);
        this.right = Math.max(0, right);
        this.bottom = Math.max(0, bottom);
    }

    /** Corner radii in the order top left, top right, bottom right, bottom left; 0 where a corner is square. */
    static SafeArea of(int cutoutLeft, int cutoutTop, int cutoutRight, int cutoutBottom, int[] radii) {
        int tl = radii[0], tr = radii[1], br = radii[2], bl = radii[3];
        return new SafeArea(Math.max(cutoutLeft, corner(Math.max(tl, bl))), Math.max(cutoutTop, corner(Math.max(tl, tr))),
                Math.max(cutoutRight, corner(Math.max(tr, br))), Math.max(cutoutBottom, corner(Math.max(bl, br))));
    }

    /** A panel in a rounded corner clears the arc once it is 30% of the radius in from both edges (rounded up). */
    private static int corner(int radius) {
        return radius <= 0 ? 0 : (radius * 3 + 9) / 10;
    }

    @Override
    public boolean equals(Object other) {
        if (!(other instanceof SafeArea)) return false;
        SafeArea o = (SafeArea) other;
        return left == o.left && top == o.top && right == o.right && bottom == o.bottom;
    }

    @Override
    public int hashCode() {
        return ((left * 31 + top) * 31 + right) * 31 + bottom;
    }

    @Override
    public String toString() {
        return left + "," + top + "," + right + "," + bottom;
    }
}
