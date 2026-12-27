// SPDX-License-Identifier: GPL-3.0-or-later
//
// A row of views, each as wide as it needs, that goes on in the next line where the page is too narrow for all of them.
package org.openquestvr.userspace;

import android.content.Context;
import android.view.View;
import android.view.ViewGroup;

final class FlowRow extends ViewGroup {
    private final int gap;

    FlowRow(Context context, int gap) {
        super(context);
        this.gap = gap;
    }

    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec);
        int child = MeasureSpec.makeMeasureSpec(width, MeasureSpec.AT_MOST);
        int any = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED);
        for (int i = 0; i < getChildCount(); i++) {
            if (getChildAt(i).getVisibility() != GONE) {
                getChildAt(i).measure(child, any);
            }
        }
        setMeasuredDimension(width, place(width, false));
    }

    @Override
    protected void onLayout(boolean changed, int l, int t, int r, int b) {
        place(r - l, true);
    }

    // The height all lines take in WIDTH; MOVE also puts the views there.
    private int place(int width, boolean move) {
        int x = 0;
        int y = 0;
        int line = 0;
        for (int i = 0; i < getChildCount(); i++) {
            View v = getChildAt(i);
            if (v.getVisibility() == GONE) {
                continue;
            }
            if (x > 0 && x + v.getMeasuredWidth() > width) {
                x = 0;
                y += line;
                line = 0;
            }
            if (move) {
                v.layout(x, y, x + v.getMeasuredWidth(), y + v.getMeasuredHeight());
            }
            x += v.getMeasuredWidth() + gap;
            line = Math.max(line, v.getMeasuredHeight());
        }
        return y + line;
    }
}
