#include "pch.h"
#include "WindowAnimator.h"
#include <AppState.h>
#include <algorithm>
#include <cmath>

WindowAnimator& WindowAnimator::Get() {
    static WindowAnimator inst;
    return inst;
}

void WindowAnimator::Init(WindowHandle hwnd) {
    m_hwnd = hwnd;
    m_alpha = 255;
    m_hidden = false;
    m_animating = false;
    UpdateSide();
}

void WindowAnimator::Reset() {
    if (m_animTimer) { StopWindowTimer(m_hwnd, m_animTimer); m_animTimer = 0; }
    m_animating = false;
    m_alpha = 255;
    m_hidden = false;
    SetWindowAlpha(m_hwnd, 255);
}

void WindowAnimator::UpdateSide() {
    RECT rc = GetWindowRectPlat(m_hwnd);
    RECT work = GetMonitorWorkAreaPlat(m_hwnd);   // ★ 当前显示器

    int winW = rc.right - rc.left;
    int workW = work.right - work.left;
    int centerX = rc.left + winW / 2;
    int workMid = work.left + workW / 2;

    m_side = (centerX < workMid) ? 0 : 1;

    // ★ 绝对坐标：副屏在左边时 work.left = -1920
    m_displayX = (m_side == 0) ? work.left : (work.right - winW);
    m_displayY = rc.top;
}

void WindowAnimator::HideShow(bool hide) {
    if (m_animating) return;

    RECT cur = GetWindowRectPlat(m_hwnd);
    int winW = cur.right - cur.left;
    int winH = cur.bottom - cur.top;
    RECT target = cur;
    BYTE targetAlpha = 255;

    m_animStartW = winW;
    m_animStartH = winH;

    if (hide) {
        targetAlpha = 0;
        if (g_enableSnapToEdge.Get()) {
            RECT work = GetMonitorWorkAreaPlat(m_hwnd);   // ★ 当前显示器
            if (m_side == 0) {
                target.left = work.left - winW;
                target.right = work.left;
            }
            else {
                target.left = work.right;
                target.right = work.right + winW;
            }
            m_animTargetW = winW;
            m_animTargetH = winH;
        }
        else {
            m_animTargetW = 0;
            m_animTargetH = 0;
        }
    }
    else {
        targetAlpha = 255;
        if (g_enableSnapToEdge.Get()) {
            target.left = m_displayX;
            target.right = m_displayX + winW;
            target.top = m_displayY;
            target.bottom = m_displayY + winH;
            m_animTargetW = winW;
            m_animTargetH = winH;
        }
        else {
            ShowWindowPlat(m_hwnd);
            m_animTargetW = g_normalWidth;
            m_animTargetH = g_normalHeight;
        }
    }

    m_animStartRect = cur;
    m_animTargetRect = target;
    m_animStartAlpha = m_alpha;
    m_animTargetAlpha = targetAlpha;
    m_animStep = 0;
    m_animating = true;
    m_targetHidden = hide;

    if (m_animTimer) StopWindowTimer(m_hwnd, m_animTimer);
    m_animTimer = StartWindowTimer(m_hwnd, 10);
}

void WindowAnimator::Stop() {
    if (!m_animating) return;
    if (m_animTimer) { StopWindowTimer(m_hwnd, m_animTimer); m_animTimer = 0; }
    m_animating = false;

    RECT rc = GetWindowRectPlat(m_hwnd);
    int w = g_normalWidth > 0 ? g_normalWidth : 700;
    int h = g_normalHeight > 0 ? g_normalHeight : 230;
    MoveResizeWindowPlat(m_hwnd, rc.left, rc.top, w, h);
    SetWindowAlpha(m_hwnd, 255);
    m_alpha = 255;
    m_hidden = false;
    UpdateSide();
}

void WindowAnimator::SnapToEdge() {
    if (m_animating) return;
    if (!g_enableSnapToEdge.Get()) return;

    RECT rc = GetWindowRectPlat(m_hwnd);
    RECT work = GetMonitorWorkAreaPlat(m_hwnd);

    int winW = rc.right - rc.left;
    int winH = rc.bottom - rc.top;
    int centerX = rc.left + winW / 2;
    int workMid = work.left + (work.right - work.left) / 2;

    // ── X 方向：吸左/右 ──
    int targetX, targetSide;
    if (centerX < workMid) { targetX = work.left;         targetSide = 0; }
    else { targetX = work.right - winW; targetSide = 1; }

    // ── ★ Y 方向：靠近（含超出）上/下边缘才吸，否则保持 ──
    int targetY = rc.top;
    if (rc.top <= work.top + g_snapThreshold) {
        targetY = work.top;                       // 靠近或超出顶部 → 吸顶
    }
    else if (rc.top + winH >= work.bottom - g_snapThreshold) {
        targetY = work.bottom - winH;             // 靠近或超出底部 → 吸底
    }
    // 否则 targetY = rc.top（保持原位置）

    if (rc.left == targetX && rc.top == targetY) { UpdateSide(); return; }

    m_animStartRect = rc;
    m_animTargetRect = { targetX, targetY, targetX + winW, targetY + winH };
    m_animStartAlpha = m_alpha;
    m_animTargetAlpha = m_alpha;
    m_animStep = 0;
    m_animating = true;
    m_targetHidden = false;

    m_animStartW = m_animTargetW = winW;
    m_animStartH = m_animTargetH = winH;

    m_displayX = targetX;
    m_displayY = targetY;       // ★ 同步 Y，避免下次隐藏/显示用旧值
    m_side = targetSide;

    if (m_animTimer) StopWindowTimer(m_hwnd, m_animTimer);
    m_animTimer = StartWindowTimer(m_hwnd, 10);
}

void WindowAnimator::OnTick() {
    m_animStep++;
    float t = (float)m_animStep / m_animTotalSteps;

    if (t >= 1.0f) {
        StopWindowTimer(m_hwnd, m_animTimer);
        m_animTimer = 0;
        m_animating = false;

        int finalW = (m_animTargetW < 1) ? 1 : m_animTargetW;
        int finalH = (m_animTargetH < 1) ? 1 : m_animTargetH;
        MoveResizeWindowPlat(m_hwnd, m_animTargetRect.left, m_animTargetRect.top, finalW, finalH);
        SetWindowAlpha(m_hwnd, 255);

        if (m_targetHidden && !g_enableSnapToEdge.Get())
            HideWindowPlat(m_hwnd);

        m_alpha = m_animTargetAlpha;
        m_hidden = m_targetHidden;
        UpdateSide();
        return;
    }

    float eased = m_targetHidden ? t * t * t : 1.0f - powf(1.0f - t, 3);

    int x = m_animStartRect.left + (int)((m_animTargetRect.left - m_animStartRect.left) * eased);
    int y = m_animStartRect.top + (int)((m_animTargetRect.top - m_animStartRect.top) * eased);
    int w = m_animStartW + (int)((m_animTargetW - m_animStartW) * eased);
    int h = m_animStartH + (int)((m_animTargetH - m_animStartH) * eased);
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    BYTE alpha = (BYTE)(m_animStartAlpha + (m_animTargetAlpha - m_animStartAlpha) * eased);
    MoveResizeWindowPlat(m_hwnd, x, y, w, h);
    SetWindowAlpha(m_hwnd, alpha);
    m_alpha = alpha;
}

void WindowAnimator::BeginDrag(POINT mousePos) {
    m_dragging = true;
    m_dragStartPos = mousePos;
    RECT rc = GetWindowRectPlat(m_hwnd);
    m_windowStartPos.x = rc.left;
    m_windowStartPos.y = rc.top;
}

void WindowAnimator::UpdateDrag(POINT mousePos) {
    if (!m_dragging) return;

    int dx = mousePos.x - m_dragStartPos.x;
    int dy = mousePos.y - m_dragStartPos.y;
    int newX = m_windowStartPos.x + dx;
    int newY = m_windowStartPos.y + dy;

    RECT rc = GetWindowRectPlat(m_hwnd);
    int winW = rc.right - rc.left;
    int winH = rc.bottom - rc.top;

    // 用窗口中心判断"目标显示器"
    POINT center = { newX + winW / 2, newY + winH / 2 };
    RECT work = GetMonitorWorkAreaFromPoint(center);

    if (g_enableSnapToEdge.Get()) {
        // ★ 关键：窗口"完全在当前屏内"时，才吸附
        //   一旦跨出（哪怕 1px）= 用户在跨屏 → 自由跟
        bool fullyInsideX = (newX >= work.left) && (newX + winW <= work.right);
        bool fullyInsideY = (newY >= work.top) && (newY + winH <= work.bottom);

        if (fullyInsideX) {
            // 靠近就吸（内外都吸，因为已保证"未跨出"）
            if (newX - work.left <= g_snapThreshold)
                newX = work.left;
            else if (work.right - (newX + winW) <= g_snapThreshold)
                newX = work.right - winW;
        }
        if (fullyInsideY) {
            if (newY - work.top <= g_snapThreshold)
                newY = work.top;
            else if (work.bottom - (newY + winH) <= g_snapThreshold)
                newY = work.bottom - winH;
        }
    }

    MoveWindowPlat(m_hwnd, newX, newY);

#if PLATFORM_WINDOWS
    UpdateSide();
    RECT nr = GetWindowRectPlat(m_hwnd);
    m_windowStartPos.x = nr.left;
    m_windowStartPos.y = nr.top;
    m_dragStartPos = mousePos;
#endif
}

void WindowAnimator::EndDrag() {
    if (!m_dragging) return;
    Stop();
    m_dragging = false;
    ReleaseMouseCapture();
    SnapToEdge();
}
