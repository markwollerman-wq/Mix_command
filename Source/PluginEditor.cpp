#include "PluginEditor.h"

using namespace woller;

static const float kZoneEdges[] = { 20, 60, 250, 800, 2500, 6000, 20000 };

// ---------------------------------------------------------------------------
// Tiles
// ---------------------------------------------------------------------------
void TileStrip::layout()
{
    rects.clear();
    const int n = (int) mods.size();
    if (n == 0) return;
    const float W = (float) getWidth(), H = (float) getHeight(), gap = 6.0f, minW = 96.0f;
    const int rows = (n * (minW + gap) > W) ? 2 : 1;
    const int perRow = (n + rows - 1) / rows;
    const float tw = std::min (160.0f, (W - gap * (perRow - 1)) / perRow);
    const float th = (H - gap * (rows - 1)) / rows;
    for (int i = 0; i < n; ++i)
    {
        const int r = i / perRow, c = i % perRow;
        rects.push_back ({ c * (tw + gap), r * (th + gap), tw, th });
    }
}

void TileStrip::paint (juce::Graphics& g)
{
    layout();
    if (mods.empty())
    {
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
        g.drawText ("No MIX Scouts yet - put MIX Scout last on each bus", getLocalBounds(), juce::Justification::centred);
        return;
    }
    for (size_t i = 0; i < mods.size(); ++i)
    {
        const auto& m = mods[i];
        auto r = rects[i];
        const bool sel = m.id == selected;
        g.saveState();
        if (m.silent) g.setOpacity (0.45f);
        drawGlossPanel (g, r, 6.0f);
        if (sel)
        {
            g.setColour (Colours::neon.withAlpha (0.25f));
            g.drawRoundedRectangle (r.expanded (1.5f), 7.0f, 4.0f);
            g.setColour (Colours::neon);
            g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.5f);
        }
        const auto col = Colours::curve (m.colourIndex);
        g.setColour (col);
        g.fillRoundedRectangle (r.withWidth (5.0f).reduced (0, 6.0f).translated (5.0f, 0), 2.0f);

        const bool compact = r.getHeight() < 40.0f;
        auto text = r.withTrimmedLeft (16.0f).withTrimmedRight (22.0f);
        juce::String name (juce::CharPointer_UTF8 (m.r.name), 32);
        g.setColour (Colours::text);
        g.setFont (juce::FontOptions (compact ? 12.0f : 14.0f, juce::Font::bold));
        g.drawFittedText (name.toUpperCase() + (m.r.fixActive ? " *" : ""), text.removeFromTop (compact ? r.getHeight() : r.getHeight() * 0.55f).toNearestInt(),
                          compact ? juce::Justification::centredLeft : juce::Justification::bottomLeft, 1, 0.7f);
        if (! compact)
        {
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (11.0f));
            juce::String sub = roleInfo (m.r.roleId).name;
            if (m.silent) sub = "silent";
            if (m.basic) sub << " - basic";
            if (m.newer) sub << " - newer Scout";
            g.drawFittedText (sub, text.toNearestInt(), juce::Justification::topLeft, 1, 0.7f);
        }
        const juce::Colour led = m.status < 0 ? Colours::textDim : Colours::status (m.status);
        drawLed (g, { r.getRight() - 12.0f, r.getCentreY() }, 4.0f, led, m.status >= 0 && ! m.silent);
        g.restoreState();
    }
}

void TileStrip::mouseDown (const juce::MouseEvent& e)
{
    layout();
    for (size_t i = 0; i < rects.size(); ++i)
        if (rects[i].contains (e.position) && onSelect) onSelect (mods[i].id);
}

// ---------------------------------------------------------------------------
// Graph
// ---------------------------------------------------------------------------
juce::Rectangle<float> SpectralGraph::plotArea() const
{
    return getLocalBounds().toFloat().reduced (10.0f, 8.0f).withTrimmedLeft (26.0f).withTrimmedBottom (64.0f);
}

void SpectralGraph::paint (juce::Graphics& g)
{
    drawGlossPanel (g, getLocalBounds().toFloat(), 8.0f);
    const auto plot = plotArea();
    const float lo = std::log10 (20.0f), hi = std::log10 (20000.0f);
    auto xOf = [&] (float f) { return plot.getX() + (std::log10 (f) - lo) / (hi - lo) * plot.getWidth(); };
    const float dbTop = -6.0f, dbBot = -90.0f;
    auto yOf = [&] (float db) { return plot.getY() + (dbTop - juce::jlimit (dbBot, dbTop, db)) / (dbTop - dbBot) * plot.getHeight(); };

    // zone bands + grid
    for (int z = 0; z < kNumZones; ++z)
    {
        const float x0 = xOf (kZoneEdges[z]), x1 = xOf (kZoneEdges[z + 1]);
        if (z % 2 == 1) { g.setColour (juce::Colours::white.withAlpha (0.025f)); g.fillRect (x0, plot.getY(), x1 - x0, plot.getHeight()); }
        if (z > 0) { g.setColour (Colours::edge); g.drawVerticalLine ((int) x0, plot.getY(), plot.getBottom()); }
    }
    g.setFont (juce::FontOptions (10.0f));
    for (float db = -12.0f; db >= -84.0f; db -= 12.0f)
    {
        g.setColour (juce::Colours::white.withAlpha (0.05f));
        g.drawHorizontalLine ((int) yOf (db), plot.getX(), plot.getRight());
        g.setColour (Colours::textDim);
        g.drawText (juce::String ((int) db), (int) plot.getX() - 30, (int) yOf (db) - 6, 26, 12, juce::Justification::centredRight);
    }
    for (float f : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
    {
        g.setColour (Colours::textDim);
        g.drawText (f >= 1000 ? juce::String ((int) (f / 1000)) + "k" : juce::String ((int) f), (int) xOf (f) - 20,
                    (int) plot.getBottom() + 2, 40, 12, juce::Justification::centred);
    }

    auto pathOf = [&] (const float* d)
    {
        juce::Path p;
        for (int b = 0; b < kNumBands; ++b)
        {
            const float x = xOf (bandCentres()[b]), y = yOf (d[b]);
            if (b == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        return p;
    };

    // overlap shading: the shared area under both clashing curves
    for (int b = 1; b <= 29; ++b)
    {
        const float sev = ui.bandClash[b];
        if (sev < 0.15f || ui.clashA[b] < 0 || ui.clashB[b] < 0) continue;
        const auto& A = ui.modules[(size_t) ui.clashA[b]];
        const auto& B = ui.modules[(size_t) ui.clashB[b]];
        const float lower = std::min (A.post[b], B.post[b]);
        const float x0 = xOf (bandCentres()[b] * 0.891f), x1 = xOf (bandCentres()[b] * 1.122f);
        const float y = yOf (lower);
        const auto c = sev >= 0.5f ? Colours::red : Colours::yellow;
        g.setGradientFill (juce::ColourGradient (c.withAlpha (0.18f + 0.4f * sev), 0, y, c.withAlpha (0.02f), 0, plot.getBottom(), false));
        g.fillRect (x0, y, x1 - x0, plot.getBottom() - y);
    }

    // target (dashed) + master
    if (ui.hasSignal)
    {
        juce::Path dashed;
        const float dash[] = { 6.0f, 4.0f };
        juce::PathStrokeType (1.5f).createDashedStroke (dashed, pathOf (ui.target), dash, 2);
        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.fillPath (dashed);
        g.setColour (juce::Colours::white.withAlpha (0.8f));
        g.strokePath (pathOf (ui.master), juce::PathStrokeType (1.2f));
    }

    // modules
    const bool anySel = selected != 0;
    for (int pass = 0; pass < 2; ++pass)
        for (auto& m : ui.modules)
        {
            const bool sel = m.id == selected;
            if ((pass == 1) != sel || m.silent) continue;
            const auto col = Colours::curve (m.colourIndex);
            const float alpha = (! anySel || sel) ? 1.0f : 0.45f;
            if (viewMode != 1)   // pre
            {
                juce::Path d;
                const float dash[] = { 3.0f, 3.0f };
                juce::PathStrokeType (sel ? 1.8f : 1.1f).createDashedStroke (d, pathOf (m.pre), dash, 2);
                g.setColour (col.withAlpha (alpha * (viewMode == 2 ? 0.6f : 1.0f)));
                g.fillPath (d);
            }
            if (viewMode != 0)   // post
            {
                auto p = pathOf (m.post);
                if (sel)
                {
                    juce::Path fill (p);
                    fill.lineTo (xOf (20000), plot.getBottom()); fill.lineTo (xOf (20), plot.getBottom()); fill.closeSubPath();
                    g.setGradientFill (juce::ColourGradient (col.withAlpha (0.25f), 0, plot.getY(), col.withAlpha (0.0f), 0, plot.getBottom(), false));
                    g.fillPath (fill);
                    g.setColour (col.withAlpha (0.3f));
                    g.strokePath (p, juce::PathStrokeType (6.0f));
                }
                g.setColour (col.withAlpha (alpha));
                g.strokePath (p, juce::PathStrokeType (sel ? 2.4f : 1.4f));
            }
        }

    // zone lights strip
    const float zy = plot.getBottom() + 18.0f;
    for (int z = 0; z < kNumZones; ++z)
    {
        const float x0 = xOf (kZoneEdges[z]), x1 = xOf (kZoneEdges[z + 1]);
        auto cell = juce::Rectangle<float> (x0 + 2, zy, x1 - x0 - 4, 38.0f);
        g.setColour (Colours::bg.withAlpha (0.6f));
        g.fillRoundedRectangle (cell, 5.0f);
        const int st = ui.zoneStatus[z];
        const auto col = st < 0 ? Colours::textDim : Colours::status (st);
        drawLed (g, { cell.getX() + 12.0f, cell.getCentreY() }, 5.0f, col, st >= 0);
        g.setColour (Colours::text);
        g.setFont (juce::FontOptions (cell.getWidth() < 90 ? 10.5f : 12.0f, juce::Font::bold));
        g.drawFittedText (zoneName (z), cell.withTrimmedLeft (24).withTrimmedBottom (18).toNearestInt(), juce::Justification::bottomLeft, 1, 0.6f);
        juce::String why = "no signal";
        if (st >= 0)
        {
            if (ui.zoneClash[z] >= 0.2f) why = ui.zoneClash[z] >= 0.5f ? "clash" : "some overlap";
            else if (ui.zoneMono[z] < -3.5f) why = juce::String (ui.zoneMono[z], 1) + " dB in mono";
            else if (std::abs (ui.zoneDev[z]) >= 2.5f) why = (ui.zoneDev[z] > 0 ? "+" : "") + juce::String (ui.zoneDev[z], 1) + " dB vs target";
            else why = "OK";
        }
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.5f));
        g.drawFittedText (why, cell.withTrimmedLeft (24).withTrimmedTop (20).toNearestInt(), juce::Justification::topLeft, 1, 0.6f);
    }
}

// ---------------------------------------------------------------------------
// Arrangement strip
// ---------------------------------------------------------------------------
juce::Rectangle<float> ArrangementStrip::barsArea() const
{
    return getLocalBounds().toFloat().reduced (10.0f, 0.0f).withTrimmedTop (28.0f).withTrimmedBottom (6.0f);
}

float ArrangementStrip::xOfBar (float bar) const
{
    const auto a = barsArea();
    return a.getX() + (bar - (float) ui.firstBar) / (float) std::max (1, nBars()) * a.getWidth();
}

int ArrangementStrip::barAt (float x) const
{
    const auto a = barsArea();
    return ui.firstBar + juce::jlimit (0, std::max (0, nBars() - 1), (int) ((x - a.getX()) / a.getWidth() * (float) nBars()));
}

int ArrangementStrip::sectionAt (int bar) const
{
    for (size_t i = 0; i < ui.sections.size(); ++i)
        if (bar >= ui.sections[i].start && bar < ui.sections[i].end) return (int) i;
    return -1;
}

static juce::Colour sectionColour (const juce::String& label)
{
    if (label.startsWith ("Drop")) return Colours::neon;
    if (label.startsWith ("Breakdown") || label.startsWith ("Break")) return juce::Colour (0xff35c8ff);
    if (label.startsWith ("Build")) return Colours::yellow;
    if (label.startsWith ("Intro") || label.startsWith ("Outro")) return Colours::textDim;
    return juce::Colour (0xffb36bff);
}

void ArrangementStrip::paint (juce::Graphics& g)
{
    drawGlossPanel (g, getLocalBounds().toFloat(), 8.0f);
    g.setColour (Colours::neon);
    g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    g.drawText ("ARRANGEMENT", 12, 6, 110, 16, juce::Justification::centredLeft);
    g.setColour (Colours::text);
    g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
    if (ui.learning)
        g.drawText ((ui.quickCapture ? "Capturing... bar " : "Learning... bar ") + juce::String (ui.learnBars)
                        + (ui.learnMaxBars > 0 ? " of " + juce::String (ui.learnMaxBars) : juce::String (" - stop the transport or press STOP when the song ends")),
                    124, 6, 560, 16, juce::Justification::centredLeft);
    else if (ui.hasLearn)
    {
        const auto col = ui.stabilityPred >= 90 ? Colours::green : ui.stabilityPred >= 75 ? Colours::yellow : Colours::red;
        g.drawText ("Stability " + juce::String (juce::roundToInt (ui.stability)) + "%", 124, 6, 110, 16, juce::Justification::centredLeft);
        g.setColour (col);
        g.drawText (juce::String (juce::CharPointer_UTF8 ("\xe2\x86\x92 ")) + juce::String (juce::roundToInt (ui.stabilityPred)) + "% after Auto Balance", 226, 6, 220, 16, juce::Justification::centredLeft);
    }

    const auto a = barsArea();
    if (! ui.hasLearn || nBars() == 0)
    {
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (13.0f));
        if (! ui.learning)
            g.drawText ("Press LEARN TRACK and play the song from start to end - or CAPTURE a few bars", a.toNearestInt(), juce::Justification::centred);
        return;
    }
    const float secH = a.getHeight() - 16.0f;
    for (size_t i = 0; i < ui.sections.size(); ++i)
    {
        const auto& s = ui.sections[i];
        auto r = juce::Rectangle<float> (xOfBar ((float) s.start), a.getY(), xOfBar ((float) s.end) - xOfBar ((float) s.start), secH).reduced (1.0f, 0.0f);
        const auto c = sectionColour (s.label);
        g.setColour (c.withAlpha (s.locked ? 0.07f : 0.18f));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (c.withAlpha ((int) i == selectedSection ? 1.0f : 0.55f));
        g.drawRoundedRectangle (r, 4.0f, (int) i == selectedSection ? 2.0f : 1.0f);
        g.setColour (s.locked ? Colours::textDim : Colours::text);
        g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
        juce::String t = (s.locked ? "LOCKED  " : "") + s.label;
        g.drawFittedText (t, r.reduced (4.0f, 2.0f).toNearestInt(), juce::Justification::topLeft, 1, 0.6f);
        if (r.getWidth() > 60 && ! s.locked)
        {
            g.setColour (s.redBars ? Colours::red : Colours::green);
            g.setFont (juce::FontOptions (10.5f));
            g.drawFittedText (s.redBars ? juce::String (s.redBars) + " red" : juce::String ("clean"), r.reduced (4.0f, 2.0f).toNearestInt(), juce::Justification::bottomLeft, 1, 0.6f);
        }
    }
    // red spots (only problems are marked)
    const float bw = a.getWidth() / (float) nBars();
    for (int i = 0; i < nBars(); ++i)
        if (ui.barStatus[(size_t) i] == 2)
        {
            const float cx = a.getX() + (i + 0.5f) * bw, cy = a.getBottom() - 7.0f;
            const float rad = std::clamp (bw * 0.35f, 2.0f, 4.5f);
            g.setColour (Colours::red.withAlpha (0.3f));
            g.fillEllipse (cx - rad * 1.8f, cy - rad * 1.8f, rad * 3.6f, rad * 3.6f);
            g.setColour (Colours::red);
            g.fillEllipse (cx - rad, cy - rad, rad * 2, rad * 2);
        }
    // playhead
    const float bar = (float) (ui.hostBeat / std::max (0.25f, ui.beatsPerBar));
    if (bar >= ui.firstBar && bar <= ui.firstBar + nBars())
    {
        g.setColour (juce::Colours::white.withAlpha (0.8f));
        g.drawVerticalLine ((int) xOfBar (bar), a.getY() - 2, a.getBottom());
    }
    if (dragIdx > 0 && dragBar >= 0)
    {
        g.setColour (Colours::neon);
        g.fillRect (xOfBar ((float) dragBar) - 1.0f, a.getY() - 3, 2.0f, a.getHeight() + 3);
    }
}

void ArrangementStrip::mouseDown (const juce::MouseEvent& e)
{
    if (! ui.hasLearn || nBars() == 0 || ! barsArea().expanded (0, 4).contains (e.position)) return;
    dragIdx = -1;
    for (size_t i = 1; i < ui.sections.size(); ++i)
        if (std::abs (e.position.x - xOfBar ((float) ui.sections[i].start)) < 5.0f && ! e.mods.isPopupMenu()) { dragIdx = (int) i; dragBar = ui.sections[i].start; return; }
    const int bar = barAt (e.position.x);
    const int idx = sectionAt (bar);
    selectedSection = idx;
    repaint();
    if (idx < 0 || ! e.mods.isPopupMenu()) return;
    const auto& s = ui.sections[(size_t) idx];
    juce::PopupMenu m;
    m.addSectionHeader (s.label + " - bars " + juce::String (s.start - ui.firstBar + 1) + "-" + juce::String (s.end - ui.firstBar));
    m.addItem (1, "Rename...");
    m.addItem (2, "Split at bar " + juce::String (bar - ui.firstBar + 1), bar > s.start && bar < s.end);
    m.addItem (3, "Merge with next section", idx + 1 < (int) ui.sections.size());
    m.addItem (4, s.locked ? "Unlock (allow fixes here)" : "Lock (don't touch this section)");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(),
                     [this, idx, bar] (int r)
                     {
                         if (r == 1 && onRename) onRename (idx);
                         if (r == 2 && onSplit) onSplit (idx, bar);
                         if (r == 3 && onMerge) onMerge (idx);
                         if (r == 4 && onLock) onLock (idx);
                     });
}

void ArrangementStrip::mouseDrag (const juce::MouseEvent& e)
{
    if (dragIdx <= 0) return;
    dragBar = juce::roundToInt ((e.position.x - barsArea().getX()) / barsArea().getWidth() * (float) nBars()) + ui.firstBar;
    repaint();
}

void ArrangementStrip::mouseUp (const juce::MouseEvent&)
{
    if (dragIdx > 0 && dragBar >= 0 && onMove && dragBar != ui.sections[(size_t) dragIdx].start) onMove (dragIdx, dragBar);
    dragIdx = -1; dragBar = -1;
    repaint();
}

void ArrangementStrip::mouseMove (const juce::MouseEvent& e)
{
    if (! ui.hasLearn || nBars() == 0 || ! barsArea().contains (e.position)) { setTooltip ({}); return; }
    const int bar = barAt (e.position.x);
    const int i = bar - ui.firstBar;
    const int sec = sectionAt (bar);
    juce::String t = "Bar " + juce::String (i + 1);
    if (sec >= 0) t << "  -  " << ui.sections[(size_t) sec].label;
    if (i >= 0 && i < (int) ui.barIssue.size() && ui.barIssue[(size_t) i].isNotEmpty())
    {
        t << "\n" << ui.barIssue[(size_t) i];
        if (ui.barStatus[(size_t) i] == 2) t << (ui.barPred[(size_t) i] < 2 ? "\nFixed by the plan" : "\nStill red after the plan - check by hand");
    }
    t << "\nRight-click: rename, split, merge, lock. Drag a boundary to move it.";
    setTooltip (t);
}

// ---------------------------------------------------------------------------
// Fix list (two lines: what + do it yourself)
// ---------------------------------------------------------------------------
void FixList::setItems (const std::vector<FixItem>& it, const juce::String& emptyText)
{
    items = it; empty = emptyText;
    setSize (getWidth(), preferredHeight());
    repaint();
}

void FixList::paint (juce::Graphics& g)
{
    if (items.empty())
    {
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (14.0f));
        g.drawFittedText (empty, getLocalBounds().reduced (12, 0).withHeight (rowH * 2), juce::Justification::centredLeft, 2);
        return;
    }
    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto& it = items[i];
        auto r = juce::Rectangle<int> (0, (int) i * rowH, getWidth(), rowH);
        if (i % 2 == 0) { g.setColour (juce::Colours::white.withAlpha (0.025f)); g.fillRect (r); }
        auto box = r.removeFromLeft (30).withSizeKeepingCentre (14, 14).toFloat();
        if (it.kind != FixItem::None)
        {
            g.setColour (Colours::edge);
            g.drawRoundedRectangle (box, 3.0f, 1.2f);
            if (it.ticked) { g.setColour (Colours::neon); g.fillRoundedRectangle (box.reduced (3.0f), 2.0f); }
        }
        auto pill = r.removeFromLeft (44).withSizeKeepingCentre (38, 16).toFloat();
        const auto c = it.kind == FixItem::Makeup ? Colours::textDim : Colours::status (it.status);
        g.setColour (c.withAlpha (0.18f));
        g.fillRoundedRectangle (pill, 8.0f);
        g.setColour (c);
        g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
        g.drawText (it.kind == FixItem::Makeup ? "GAIN" : it.status >= 2 ? "RED" : it.status == 1 ? "YEL" : "GRN", pill.toNearestInt(), juce::Justification::centred);
        if (it.applied && it.kind != FixItem::None)
        {
            auto ap = r.removeFromRight (80);
            g.setColour (Colours::green);
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            g.drawText ("APPLIED", ap, juce::Justification::centred);
        }
        auto top = r.reduced (6, 0).removeFromTop (rowH / 2 + 2).withTrimmedTop (3);
        auto bot = r.reduced (6, 0).withTrimmedTop (rowH / 2 + 1);
        g.setColour (it.kind == FixItem::None ? Colours::textDim : Colours::text);
        g.setFont (juce::FontOptions (13.0f, (it.cat == FixItem::Clash || it.cat == FixItem::Duck) ? juce::Font::bold : juce::Font::plain));
        g.drawFittedText (it.text, top, juce::Justification::centredLeft, 1, 0.75f);
        juce::String sub;
        if (it.where.isNotEmpty()) sub << "[" << it.where << "]  ";
        if (it.diy.isNotEmpty()) sub << "Do it yourself: " << it.diy;
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (11.5f));
        g.drawFittedText (sub, bot, juce::Justification::centredLeft, 1, 0.7f);
    }
}

void FixList::mouseDown (const juce::MouseEvent& e)
{
    const int i = e.y / rowH;
    if (i >= 0 && i < (int) items.size() && e.x < 74 && items[(size_t) i].kind != FixItem::None)
    {
        items[(size_t) i].ticked = ! items[(size_t) i].ticked;
        if (onToggle) onToggle (i, items[(size_t) i].ticked);
        repaint();
    }
}

void FixList::mouseMove (const juce::MouseEvent& e)
{
    const int i = e.y / rowH;
    if (i < 0 || i >= (int) items.size()) { setTooltip ({}); return; }
    const auto& it = items[(size_t) i];
    setTooltip (it.text + (it.diy.isNotEmpty() ? "\n\nDo it yourself: " + it.diy : juce::String()) + (it.where.isNotEmpty() ? "\nFrom: " + it.where : juce::String()));
}

// ---------------------------------------------------------------------------
void ScoreDisplay::setScore (const UiState& u)
{
    score = u.score; signal = u.hasSignal;
    setTooltip ("Clashes " + juce::String (juce::roundToInt (u.scoreMask)) + "% (x40%)\n"
                "Tonal match " + juce::String (juce::roundToInt (u.scoreTone)) + "% (x25%)\n"
                "Mono " + juce::String (juce::roundToInt (u.scoreMono)) + "% (x20%)\n"
                "Level balance " + juce::String (juce::roundToInt (u.scoreLevel)) + "% (x15%)");
    repaint();
}

void ScoreDisplay::paint (juce::Graphics& g)
{
    auto r = getLocalBounds();
    g.setColour (Colours::textDim);
    g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    g.drawText ("MIX SCORE", r.removeFromTop (14), juce::Justification::centredRight);
    const int s = juce::roundToInt (score);
    const auto c = ! signal ? Colours::textDim : s >= 80 ? Colours::green : s >= 60 ? Colours::yellow : Colours::red;
    drawNeonText (g, signal ? juce::String (s) + "%" : juce::String ("--"), r, 34.0f, juce::Justification::centredRight, c);
}

// ---------------------------------------------------------------------------
// Editor
// ---------------------------------------------------------------------------
MixCommandEditor::MixCommandEditor (MixCommandProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&look);

    for (int i = 0; i < kNumGenres; ++i) targetBox.addItem (genre (i).name, i + 1);
    targetBox.addSeparator();
    targetBox.addItem ("Reference track", 100);
    targetBox.onChange = [this]
    {
        const int id = targetBox.getSelectedId();
        if (id == 100) proc.setUseReference (true);
        else if (id > 0) { proc.setUseReference (false); proc.setGenre (id - 1); }
        refreshTargetControls();
    };
    addAndMakeVisible (targetBox);

    for (int i = 0; i < kNumGenres; ++i) levelsBox.addItem (genre (i).name, i + 1);
    levelsBox.onChange = [this] { if (levelsBox.getSelectedId() > 0) proc.setGenre (levelsBox.getSelectedId() - 1); };
    addChildComponent (levelsBox);
    levelsLabel.setText ("LEVELS FROM", juce::dontSendNotification);
    levelsLabel.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    levelsLabel.setColour (juce::Label::textColourId, Colours::textDim);
    addChildComponent (levelsLabel);

    loadRefButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a reference track", juce::File(), "*.wav;*.aif;*.aiff;*.mp3;*.flac");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc) { if (fc.getResult().existsAsFile()) proc.loadReference (fc.getResult()); });
    };
    addChildComponent (loadRefButton);
    refLabel.setFont (juce::FontOptions (12.0f));
    refLabel.setColour (juce::Label::textColourId, Colours::textDim);
    addChildComponent (refLabel);

    abButton.setClickingTogglesState (true);
    abButton.setTooltip ("Play the reference at matched loudness instead of your mix");
    abAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "abRef", abButton);
    addChildComponent (abButton);

    monoButton.setClickingTogglesState (true);
    monoButton.setTooltip ("Listen to the master in mono: if nothing disappears, the mix holds up everywhere");
    monoAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "monoListen", monoButton);
    addAndMakeVisible (monoButton);
    addAndMakeVisible (scoreDisplay);

    tiles.onSelect = [this] (uint64_t id) { selectedId = id; };
    addAndMakeVisible (tiles);

    strip.onRename = [this] (int idx)
    {
        if (idx < 0 || idx >= (int) ui.sections.size()) return;
        auto* w = new juce::AlertWindow ("Rename section", "", juce::MessageBoxIconType::NoIcon, this);
        w->addTextEditor ("name", ui.sections[(size_t) idx].label);
        w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w, idx] (int r)
        {
            if (r == 1) proc.getBrain().renameSection (idx, w->getTextEditorContents ("name"));
        }), true);
    };
    strip.onSplit = [this] (int idx, int bar) { proc.getBrain().splitSection (idx, bar); };
    strip.onMerge = [this] (int idx) { proc.getBrain().mergeWithNext (idx); };
    strip.onLock  = [this] (int idx) { proc.getBrain().toggleLock (idx); };
    strip.onMove  = [this] (int idx, int bar) { proc.getBrain().moveBoundary (idx, bar); };
    addAndMakeVisible (strip);

    learnButton.setTooltip ("Play the whole song: MIX Command learns every bar and finds the sections");
    learnButton.onClick = [this] { if (ui.learning) proc.getBrain().stopLearn(); else proc.getBrain().startLearn (0); };
    for (int b : { 4, 8, 16 }) barsBox.addItem (juce::String (b) + " bars", b);
    barsBox.setSelectedId (proc.captureBars, juce::dontSendNotification);
    barsBox.onChange = [this] { proc.captureBars = barsBox.getSelectedId(); };
    captureButton.setTooltip ("Quick check: learn just a few bars as one section");
    captureButton.onClick = [this] { if (ui.learning) proc.getBrain().stopLearn(); else proc.getBrain().startLearn (proc.captureBars); };
    addAndMakeVisible (learnButton); addAndMakeVisible (barsBox); addAndMakeVisible (captureButton);

    addAndMakeVisible (graph);
    auto setupView = [this] (juce::TextButton& b, int mode) { b.onClick = [this, mode] { proc.viewMode = mode; }; addAndMakeVisible (b); };
    setupView (viewPre, 0); setupView (viewPost, 1); setupView (viewBoth, 2);

    applySelButton.onClick = [this] { proc.getBrain().apply (selectedId, true); };
    applyBusButton.onClick = [this] { proc.getBrain().apply (selectedId, false); };
    undoButton.onClick = [this] { proc.getBrain().undo (selectedId); };
    keepLoudButton.setClickingTogglesState (true);
    keepLoudButton.setToggleState (proc.keepLoudness, juce::dontSendNotification);
    keepLoudButton.setTooltip ("Add back the level the fixes take out, so your limiter is hit just as hard");
    keepLoudButton.onClick = [this] { proc.keepLoudness = keepLoudButton.getToggleState(); proc.getBrain().setKeepLoudness (proc.keepLoudness); };
    autoButton.setTooltip ("Apply every bus's plan in one go (locked sections are left alone)");
    autoButton.onClick = [this] { proc.getBrain().autoBalance(); };
    for (auto* b : { &applySelButton, &applyBusButton, &undoButton, &keepLoudButton, &autoButton }) addAndMakeVisible (b);

    selectedLabel.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    selectedLabel.setColour (juce::Label::textColourId, Colours::text);
    addAndMakeVisible (selectedLabel);
    infoLabel.setFont (juce::FontOptions (11.5f));
    infoLabel.setColour (juce::Label::textColourId, Colours::textDim);
    addAndMakeVisible (infoLabel);

    fixList.onToggle = [this] (int i, bool on) { proc.getBrain().setTicked (selectedId, i, on); };
    fixView.setViewedComponent (&fixList, false);
    fixView.setScrollBarsShown (true, false);
    addAndMakeVisible (fixView);

    targetBox.setSelectedId (proc.getUseReference() ? 100 : proc.getGenre() + 1, juce::dontSendNotification);
    refreshTargetControls();
    setSize (1100, 840);
    startTimerHz (25);
}

MixCommandEditor::~MixCommandEditor() { setLookAndFeel (nullptr); }

void MixCommandEditor::refreshTargetControls()
{
    const bool r = proc.getUseReference();
    loadRefButton.setVisible (r); refLabel.setVisible (r); abButton.setVisible (r);
    levelsBox.setVisible (r); levelsLabel.setVisible (r);
    levelsBox.setSelectedId (proc.getGenre() + 1, juce::dontSendNotification);
}

void MixCommandEditor::paint (juce::Graphics& g)
{
    g.fillAll (Colours::bg);
    g.setColour (Colours::textDim);
    g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    g.drawText ("WOLLER", 16, 8, 100, 16, juce::Justification::centredLeft);
    drawNeonText (g, "MIX COMMAND", { 16, 22, 260, 34 }, 28.0f);
    g.setColour (Colours::textDim);
    g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    g.drawText ("TARGET", 290, 8, 80, 14, juce::Justification::centredLeft);
    if (ui.bpm > 0) g.drawText (juce::String (ui.bpm, 1) + " BPM", 836, 8, 90, 14, juce::Justification::centredLeft);
    drawGlossPanel (g, juce::Rectangle<float> (8.0f, 560.0f, (float) getWidth() - 16.0f, 272.0f), 8.0f);
}

void MixCommandEditor::resized()
{
    targetBox.setBounds (290, 24, 180, 30);
    loadRefButton.setBounds (480, 24, 140, 30);
    refLabel.setBounds (626, 6, 200, 18);
    levelsLabel.setBounds (626, 30, 84, 22);
    levelsBox.setBounds (706, 26, 120, 26);
    abButton.setBounds (760, 4, 66, 20);
    monoButton.setBounds (836, 26, 80, 28);
    scoreDisplay.setBounds (940, 6, 148, 56);

    tiles.setBounds (8, 68, getWidth() - 16, 54);
    strip.setBounds (8, 128, getWidth() - 16, 88);
    learnButton.setBounds (getWidth() - 376, 132, 130, 22);
    barsBox.setBounds (getWidth() - 238, 132, 86, 22);
    captureButton.setBounds (getWidth() - 146, 132, 126, 22);

    graph.setBounds (8, 222, getWidth() - 16, 332);
    viewPre.setBounds (getWidth() - 186, 230, 54, 22);
    viewPost.setBounds (getWidth() - 128, 230, 54, 22);
    viewBoth.setBounds (getWidth() - 70, 230, 54, 22);

    selectedLabel.setBounds (20, 568, 400, 24);
    infoLabel.setBounds (20, 590, 400, 16);
    applySelButton.setBounds (430, 570, 130, 30);
    applyBusButton.setBounds (566, 570, 104, 30);
    undoButton.setBounds (676, 570, 92, 30);
    keepLoudButton.setBounds (774, 570, 130, 30);
    autoButton.setBounds (910, 570, 172, 30);
    fixView.setBounds (16, 612, getWidth() - 32, 214);
    fixList.setSize (fixView.getWidth() - 10, fixList.preferredHeight());
}

void MixCommandEditor::timerCallback()
{
    ui = proc.getBrain().getUi();
    bool found = false;
    for (auto& m : ui.modules) found |= m.id == selectedId;
    if (! found) selectedId = ui.modules.empty() ? 0 : ui.modules.front().id;

    tiles.setData (ui.modules, selectedId);
    strip.setData (ui);
    graph.setData (ui, selectedId, proc.viewMode);
    scoreDisplay.setScore (ui);
    viewPre.setToggleState (proc.viewMode == 0, juce::dontSendNotification);
    viewPost.setToggleState (proc.viewMode == 1, juce::dontSendNotification);
    viewBoth.setToggleState (proc.viewMode == 2, juce::dontSendNotification);
    if (proc.getUseReference()) refLabel.setText (proc.getReferenceStatus(), juce::dontSendNotification);
    repaint (836, 8, 90, 14);

    learnButton.setButtonText (ui.learning && ! ui.quickCapture ? "STOP LEARNING" : "LEARN TRACK");
    learnButton.setToggleState (ui.learning && ! ui.quickCapture, juce::dontSendNotification);
    captureButton.setButtonText (ui.learning && ui.quickCapture ? "CANCEL" : "CAPTURE");
    captureButton.setToggleState (ui.learning && ui.quickCapture, juce::dontSendNotification);
    learnButton.setEnabled (! (ui.learning && ui.quickCapture));
    captureButton.setEnabled (! (ui.learning && ! ui.quickCapture));

    const ModuleView* sel = nullptr;
    for (auto& m : ui.modules) if (m.id == selectedId) sel = &m;
    if (sel)
        selectedLabel.setText ("SELECTED: " + juce::String (juce::CharPointer_UTF8 (sel->r.name), 32).toUpperCase() + "  -  "
                               + roleInfo (sel->r.roleId).name + (sel->r.allowCommand ? "" : "  (Allow Command is OFF)"), juce::dontSendNotification);
    else selectedLabel.setText ("SELECTED: none", juce::dontSendNotification);
    infoLabel.setText ((ui.hasLearn ? ui.learnInfo + "  -  " : juce::String()) + "target: " + ui.targetName
                           + (ui.makeupDb > 0 ? "  -  make-up +" + juce::String (ui.makeupDb, 1) + " dB" : juce::String()),
                       juce::dontSendNotification);

    std::vector<FixItem> items;
    juce::String empty = "Press LEARN TRACK and play the song through (or CAPTURE a few bars) to get fixes for every bus.";
    if (sel)
    {
        auto it = ui.plans.find (sel->id);
        if (it != ui.plans.end()) items = it->second;
        else if (ui.hasLearn) empty = "This bus wasn't playing while MIX Command learned - learn again with it playing.";
    }
    fixList.setItems (items, empty);
    fixList.setSize (fixView.getWidth() - 10, fixList.preferredHeight());
    const bool hasPlan = ! items.empty();
    applySelButton.setEnabled (hasPlan && sel);
    applyBusButton.setEnabled (hasPlan && sel);
    autoButton.setEnabled (! ui.plans.empty());
    undoButton.setEnabled (sel && sel->undoDepth > 0);
    undoButton.setButtonText (sel && sel->undoDepth > 0 ? "UNDO (" + juce::String (sel->undoDepth) + ")" : "UNDO");
}
