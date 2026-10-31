    // Dimension annotations (Advanced Sketching, Order 4): driving and reference dimensions drawn on the sketch canvas, their selection and label dragging.
    // Included inside CadWorkspacePanel::SketchCanvas after the constraint glyphs. Everything is computed in the sketch's own (u, v) coordinates and
    // only converted to pixels at the end, so the annotations stay correct and the text stays upright on a rotated sketch plane.
    juce::var dimensionCache; juce::String dimensionCacheSketch; std::uint64_t dimensionCacheRevision = ~0ull;
    struct DimensionDrag { bool active = false, moved = false; juce::String id; juce::Point<float> press; double startU = 0.0, startV = 0.0, u = 0.0, v = 0.0; } dimensionDrag;

    void refreshDimensionCache()
    {
        const auto revision = (std::uint64_t) owner.service->document().revision();
        if (dimensionCacheSketch == sketchId && dimensionCacheRevision == revision) return;
        dimensionCacheSketch = sketchId; dimensionCacheRevision = revision; dimensionCache = juce::var();
        juce::String err;
        if (!owner.service->document().sketchDimensionList(sketchId, dimensionCache, err)) dimensionCache = juce::var();
    }
    juce::var dimensionById(const juce::String& id) const
    {
        if (auto* list = dimensionCache["dimensions"].getArray()) for (const auto& d : *list) if (d["id"].toString() == id) return d;
        return {};
    }
    bool isDimensionChip(const juce::String& id) const { return dimensionById(id).isObject(); }

    void paintDimensions(juce::Graphics& g, const std::vector<djehuti::cad::CadSketchEntity>& entities)
    {
        refreshDimensionCache();
        const auto* list = dimensionCache["dimensions"].getArray(); if (list == nullptr) return;
        using Pt = juce::Point<double>;
        const auto entityFor = [&](const juce::String& token) -> const djehuti::cad::CadSketchEntity*
        { const auto id = token.upToFirstOccurrenceOf(":", false, false); for (const auto& e : entities) if (e.id == id) return &e; return nullptr; };
        const double base = 14.0 / juce::jmax(scale, 1.0e-6);          // default distance of an annotation from the geometry, in sketch units
        const auto px = [&](Pt p) { return toPoint(p.x, p.y); };
        const auto arrow = [&](juce::Graphics& gg, Pt tip, Pt towards)
        {
            const auto a = px(tip), b = px(towards); const auto d = b - a; const float len = std::hypot(d.x, d.y); if (len < 1.0e-3f) return;
            const auto u = d / len; const juce::Point<float> n(-u.y, u.x);
            juce::Path p; p.startNewSubPath(a); p.lineTo(a + u * 8.0f + n * 3.0f); p.lineTo(a + u * 8.0f - n * 3.0f); p.closeSubPath(); gg.fillPath(p);
        };
        const auto solid = [&](juce::Graphics& gg, Pt a, Pt b, float width) { gg.drawLine(juce::Line<float>(px(a), px(b)), width); };
        const auto dashed = [&](juce::Graphics& gg, Pt a, Pt b)
        {
            const float dash[] = { 4.0f, 3.0f }; gg.drawDashedLine(juce::Line<float>(px(a), px(b)), dash, 2, 1.0f);
        };
        const auto pointOf = [&](const juce::String& token, Pt& out) { return anchorOf(entities, token, true, out); };
        for (const auto& d : *list)
        {
            const auto id = d["id"].toString(), type = d["type"].toString(), state = d["state"].toString();
            const bool reference = d["mode"].toString() == "reference", selected = id == owner.sketchConstraintId;
            const auto first = d["first"].toString(), second = d["second"].toString();
            juce::Colour colour = reference ? juce::Colour(0xff9aa7ad) : stateColour(state);
            if (state == "invalid") colour = juce::Colour(0xffe5605a);
            if (selected) colour = selectedColour;
            double offU = (double) d["labelU"], offV = (double) d["labelV"];
            if (dimensionDrag.active && dimensionDrag.id == id) { offU = dimensionDrag.u; offV = dimensionDrag.v; }
            g.setColour(colour.withAlpha(selected ? 1.0f : 0.9f));
            Pt label;   // sketch coordinates of the label centre
            bool placed = false;
            if (type == "length" || type == "distance" || type == "pdistance" || type == "linedistance")
            {
                Pt a, b; bool ok = false;
                if (type == "length" || type == "distance")
                {
                    if (const auto* e = entityFor(first)) if (e->type == "line") { a = { e->x1, e->y1 }; b = { e->x2, e->y2 }; ok = true; }
                }
                else if (type == "pdistance") ok = pointOf(first, a) && pointOf(second, b);
                else if (pointOf(first, a))
                    if (const auto* line = entityFor(second))
                    {
                        const double dx = line->x2 - line->x1, dy = line->y2 - line->y1, l2 = dx * dx + dy * dy;
                        if (l2 > 1.0e-18) { const double t = ((a.x - line->x1) * dx + (a.y - line->y1) * dy) / l2; b = { line->x1 + t * dx, line->y1 + t * dy }; ok = true; }
                    }
                if (!ok) continue;
                const double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
                const Pt n = len > 1.0e-12 ? Pt(-dy / len, dx / len) : Pt(0.0, 1.0);
                const Pt mid((a.x + b.x) * 0.5, (a.y + b.y) * 0.5);
                if (type == "linedistance")
                {
                    label = { mid.x + n.x * base * 0.6 + offU, mid.y + n.y * base * 0.6 + offV };
                    dashed(g, a, b); arrow(g, a, b); arrow(g, b, a);
                }
                else
                {
                    label = { mid.x + n.x * base + offU, mid.y + n.y * base + offV };
                    const double s = (label.x - a.x) * n.x + (label.y - a.y) * n.y;   // the dimension line follows the label
                    const Pt a2(a.x + n.x * s, a.y + n.y * s), b2(b.x + n.x * s, b.y + n.y * s);
                    dashed(g, a, a2); dashed(g, b, b2);
                    solid(g, a2, b2, selected ? 2.0f : 1.2f); arrow(g, a2, b2); arrow(g, b2, a2);
                }
                placed = true;
            }
            else if (type == "hdistance" || type == "vdistance")
            {
                Pt a, b; if (!pointOf(first, a) || !pointOf(second, b)) continue;
                if (type == "hdistance")
                {
                    const double y = juce::jmax(a.y, b.y) + base + offV, x = (a.x + b.x) * 0.5 + offU;
                    dashed(g, a, { a.x, y }); dashed(g, b, { b.x, y }); solid(g, { a.x, y }, { b.x, y }, selected ? 2.0f : 1.2f); arrow(g, { a.x, y }, { b.x, y }); arrow(g, { b.x, y }, { a.x, y });
                    label = { x, y };
                }
                else
                {
                    const double x = juce::jmax(a.x, b.x) + base + offU, y = (a.y + b.y) * 0.5 + offV;
                    dashed(g, a, { x, a.y }); dashed(g, b, { x, b.y }); solid(g, { x, a.y }, { x, b.y }, selected ? 2.0f : 1.2f); arrow(g, { x, a.y }, { x, b.y }); arrow(g, { x, b.y }, { x, a.y });
                    label = { x, y };
                }
                placed = true;
            }
            else if (type == "radius" || type == "diameter")
            {
                const auto* e = entityFor(first); if (e == nullptr) continue;
                const Pt c = e->type == "arc" ? Pt(e->cx1, e->cy1) : Pt(e->x1, e->y1); const double r = e->radius;
                Pt dir(std::cos(juce::MathConstants<double>::pi / 4), std::sin(juce::MathConstants<double>::pi / 4));
                Pt target(c.x + dir.x * (r + base * 1.2) + offU, c.y + dir.y * (r + base * 1.2) + offV);
                const double tl = std::hypot(target.x - c.x, target.y - c.y); if (tl > 1.0e-12) dir = { (target.x - c.x) / tl, (target.y - c.y) / tl };
                const Pt onCircle(c.x + dir.x * r, c.y + dir.y * r);
                if (type == "diameter") { const Pt farEnd(c.x - dir.x * r, c.y - dir.y * r); solid(g, farEnd, onCircle, selected ? 2.0f : 1.2f); arrow(g, farEnd, onCircle); }
                else solid(g, c, onCircle, selected ? 2.0f : 1.2f);
                arrow(g, onCircle, c);
                if (tl > r) solid(g, onCircle, target, selected ? 2.0f : 1.2f);
                label = target; placed = true;
            }
            else if (type == "angle")
            {
                const auto* a = entityFor(first); const auto* b = second.isEmpty() ? nullptr : entityFor(second); if (a == nullptr) continue;
                const double rho = 38.0 / juce::jmax(scale, 1.0e-6); Pt origin; double start = 0.0, sweep = 0.0; bool ok = false;
                if (a->type == "line" && b == nullptr) { origin = { a->x1, a->y1 }; start = 0.0; sweep = std::atan2(a->y2 - a->y1, a->x2 - a->x1); ok = true; dashed(g, origin, { origin.x + rho * 1.3, origin.y }); }
                else if (a->type == "arc" && b == nullptr) { origin = { a->cx1, a->cy1 }; start = std::atan2(a->y1 - a->cy1, a->x1 - a->cx1); sweep = djehuti::cad::sketchgeom::arcSweep(*a); ok = true; }
                else if (a->type == "line" && b != nullptr && b->type == "line")
                {
                    const double ax = a->x2 - a->x1, ay = a->y2 - a->y1, bx = b->x2 - b->x1, by = b->y2 - b->y1, den = ax * by - ay * bx;
                    if (std::abs(den) > 1.0e-12) { const double t = ((b->x1 - a->x1) * by - (b->y1 - a->y1) * bx) / den; origin = { a->x1 + t * ax, a->y1 + t * ay }; }
                    else origin = { (a->x1 + a->x2) * 0.5, (a->y1 + a->y2) * 0.5 };
                    start = std::atan2(ay, ax); sweep = std::atan2(ax * by - ay * bx, ax * bx + ay * by); ok = true;
                }
                if (!ok) continue;
                juce::Path arc; const int steps = 24;
                for (int k = 0; k <= steps; ++k)
                {
                    const double t = start + sweep * k / steps; const auto p = px({ origin.x + rho * std::cos(t), origin.y + rho * std::sin(t) });
                    if (k == 0) arc.startNewSubPath(p); else arc.lineTo(p);
                }
                g.strokePath(arc, juce::PathStrokeType(selected ? 2.0f : 1.2f));
                const double mid = start + sweep * 0.5;
                label = { origin.x + (rho + base * 0.9) * std::cos(mid) + offU, origin.y + (rho + base * 0.9) * std::sin(mid) + offV };
                placed = true;
            }
            if (!placed) continue;
            // The label: a small pill with the value (reference dimensions are written in parentheses; a formula is marked fx).
            auto text = d["text"].toString(); if (d["expression"].toString().isNotEmpty()) text << " fx";
            const auto centre = px(label); const float w = 7.0f * (float) text.length() + 12.0f, h = 17.0f;
            const juce::Rectangle<float> bounds(centre.x - w * 0.5f, centre.y - h * 0.5f, w, h);
            g.setColour(juce::Colour(0xf0101a20)); g.fillRoundedRectangle(bounds, 4.0f);
            g.setColour(colour); g.drawRoundedRectangle(bounds, 4.0f, selected ? 2.0f : 1.0f);
            g.setFont(juce::Font(12.0f, reference ? juce::Font::plain : juce::Font::bold)); g.drawText(text, bounds.toNearestInt(), juce::Justification::centred, false);
            glyphChips.push_back({ id, bounds });
        }
    }
