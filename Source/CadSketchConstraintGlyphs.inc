    // Constraint glyphs, geometry states and the selected-constraint highlight (Advanced Sketching, Order 3).
    // Included inside CadWorkspacePanel::SketchCanvas. The constraint list and solve report are cached per document revision.
    struct GlyphChip { juce::String id; juce::Rectangle<float> bounds; };
    std::vector<GlyphChip> glyphChips;
    juce::var constraintCache; juce::String constraintCacheSketch; std::uint64_t constraintCacheRevision = ~0ull;
    std::map<juce::String, juce::Colour> entityTints;
    std::set<juce::String> selectedConstraintEntities;

    static juce::Colour stateColour(const juce::String& state)
    {
        return state == "conflict" ? juce::Colour(0xffe5605a) : state == "redundant" ? juce::Colour(0xffe9ad62) : juce::Colour(0xff78dcca);
    }
    void refreshConstraintCache()
    {
        const auto revision = (std::uint64_t) owner.service->document().revision();
        if (constraintCacheSketch != sketchId || constraintCacheRevision != revision)
        {
            constraintCacheSketch = sketchId; constraintCacheRevision = revision; constraintCache = juce::var(); entityTints.clear();
            juce::String err;
            if (!owner.service->document().sketchConstraintList(sketchId, constraintCache, err)) constraintCache = juce::var();
            const auto status = constraintCache["status"];
            if (auto* list = status["constrainedEntities"].getArray()) for (const auto& v : *list) entityTints[v.toString()] = juce::Colour(0xff8ee0a0);
            for (const auto* key : { "redundant", "conflicts" })
                if (auto* list = status[key].getArray())
                    for (const auto& d : *list) if (auto* ids = d["entities"].getArray()) for (const auto& v : *ids) entityTints[v.toString()] = stateColour(key[0] == 'r' ? "redundant" : "conflict");
        }
        selectedConstraintEntities.clear();
        if (owner.sketchConstraintId.isNotEmpty())
            if (auto* list = constraintCache["constraints"].getArray())
                for (const auto& c : *list)
                    if (c["id"].toString() == owner.sketchConstraintId) if (auto* ids = c["entities"].getArray()) for (const auto& v : *ids) selectedConstraintEntities.insert(v.toString());
    }
    juce::Colour tint(const juce::String& id, juce::Colour fallback) const
    {
        if (selectedConstraintEntities.count(id) != 0) return juce::Colour(0xffffdf7e);
        const auto found = entityTints.find(id);
        return found == entityTints.end() ? fallback : found->second;
    }

    // The point a token names, or a representative point of the entity (centre when `centre`).
    static bool anchorOf(const std::vector<djehuti::cad::CadSketchEntity>& entities, const juce::String& token, bool centre, Point& out)
    {
        const auto id = token.upToFirstOccurrenceOf(":", false, false), suffix = token.fromFirstOccurrenceOf(":", false, false);
        for (const auto& e : entities)
        {
            if (e.id != id) continue;
            if (suffix == "p2") { out = { e.x2, e.y2 }; return true; }
            if (suffix == "p1") { out = { e.x1, e.y1 }; return true; }
            if (suffix == "c1") { out = { e.cx1, e.cy1 }; return true; }
            if (e.type == "circle") { out = centre ? Point { e.x1, e.y1 } : Point { e.x1 + e.radius * 0.7071, e.y1 + e.radius * 0.7071 }; return true; }
            if (e.type == "arc") { if (centre) { out = { e.cx1, e.cy1 }; return true; } const auto p = djehuti::cad::sketchgeom::arcPoint(e, 0.5); out = { p.first, p.second }; return true; }
            if (e.type == "spline") { const auto pts = djehuti::cad::sketchgeom::splinePoints(e); out = { pts[pts.size() / 2].first, pts[pts.size() / 2].second }; return true; }
            if (e.type == "ellipse" || e.type == "point") { out = { e.x1, e.y1 }; return true; }
            out = { (e.x1 + e.x2) * 0.5, (e.y1 + e.y2) * 0.5 }; return true;
        }
        return false;
    }
    static std::vector<Point> samplesOf(const djehuti::cad::CadSketchEntity& e)
    {
        std::vector<Point> out;
        if (e.type == "line") for (int k = 0; k <= 24; ++k) out.push_back({ e.x1 + (e.x2 - e.x1) * k / 24.0, e.y1 + (e.y2 - e.y1) * k / 24.0 });
        else if (e.type == "circle") for (int k = 0; k < 48; ++k) out.push_back({ e.x1 + e.radius * std::cos(k * juce::MathConstants<double>::twoPi / 48.0), e.y1 + e.radius * std::sin(k * juce::MathConstants<double>::twoPi / 48.0) });
        else if (e.type == "arc") for (int k = 0; k <= 32; ++k) { const auto p = djehuti::cad::sketchgeom::arcPoint(e, k / 32.0); out.push_back({ p.first, p.second }); }
        else for (const auto& p : djehuti::cad::sketch_edit::outline(e)) out.push_back(p);
        return out;
    }
    static juce::String glyphText(const juce::var& c)
    {
        const auto t = c["type"].toString(); const double v = (double) c["value"];
        const auto num = [](double x) { return juce::String(x, 2).trimCharactersAtEnd("0").trimCharactersAtEnd("."); };
        if (t == "parallel") return "//";
        if (t == "perpendicular") return "|_";
        if (t == "collinear") return "--";
        if (t == "tangent") return "T";
        if (t == "concentric") return "@";
        if (t == "equalLength") return "=";
        if (t == "equalRadius") return "R=";
        if (t == "midpoint") return "M";
        if (t == "symmetric") return "<|>";
        if (t == "pointOn") return "on";
        if (t == "angle") return num(v) + juce::String::fromUTF8("\xc2\xb0");
        if (t == "horizontal") return "H";
        if (t == "vertical") return "V";
        if (t == "fixed") return "F";
        if (t == "radius") return "R" + num(v);
        if (t == "diameter") return "D" + num(v);
        if (t == "length" || t == "distance") return num(v);
        return t.substring(0, 1).toUpperCase();
    }
    void paintConstraints(juce::Graphics& g, const std::vector<djehuti::cad::CadSketchEntity>& entities)
    {
        glyphChips.clear();
        const auto* list = constraintCache["constraints"].getArray(); if (list == nullptr) return;
        std::map<std::pair<int, int>, int> stack;
        g.setFont(juce::Font(11.0f, juce::Font::bold));
        for (const auto& c : *list)
        {
            const auto type = c["type"].toString(); if (type == "coincident" || djehuti::cad::sketchsolver::isDimensionType(type)) continue;   // dimensions have their own annotations
            const auto first = c["first"].toString(), second = c["second"].toString(), third = c["third"].toString();
            std::vector<Point> anchors; Point p, q;
            const bool centres = type == "concentric";
            if (type == "tangent")
            {
                // The contact: the closest pair of sample points between the two curves.
                const djehuti::cad::CadSketchEntity* a = nullptr; const djehuti::cad::CadSketchEntity* b = nullptr;
                for (const auto& e : entities) { if (e.id == first.upToFirstOccurrenceOf(":", false, false)) a = &e; if (e.id == second.upToFirstOccurrenceOf(":", false, false)) b = &e; }
                if (a != nullptr && b != nullptr)
                {
                    double best = 1.0e300; Point at;
                    for (const auto& s : samplesOf(*a)) for (const auto& t : samplesOf(*b)) { const double d = std::hypot(s.x - t.x, s.y - t.y); if (d < best) { best = d; at = { (s.x + t.x) * 0.5, (s.y + t.y) * 0.5 }; } }
                    anchors.push_back(at);
                }
            }
            else if (type == "symmetric") { if (anchorOf(entities, first, false, p)) anchors.push_back(p); if (anchorOf(entities, second, false, p)) anchors.push_back(p); if (third.isNotEmpty() && !third.startsWith("axis:") && anchorOf(entities, third, false, p)) anchors.push_back(p); }
            else if (type == "parallel" || type == "perpendicular" || type == "collinear" || type == "equalLength" || type == "equalRadius" || type == "concentric")
            { if (anchorOf(entities, first, centres, p)) anchors.push_back(p); if (anchorOf(entities, second, centres, q)) anchors.push_back(q); }
            else if (anchorOf(entities, first, false, p)) anchors.push_back(p);
            for (const auto& anchor : anchors)
            {
                const auto pixel = toPoint(anchor.x, anchor.y); const auto text = glyphText(c);
                const std::pair<int, int> key { juce::roundToInt(pixel.x / 18.0f), juce::roundToInt(pixel.y / 18.0f) };
                const int slot = stack[key]++;
                const float w = juce::jmax(16.0f, 6.4f * (float) text.length() + 8.0f), h = 15.0f;
                const juce::Rectangle<float> bounds(pixel.x + 6.0f, pixel.y - 8.0f - h - 16.0f * (float) slot, w, h);
                const auto colour = stateColour(c["state"].toString()); const bool selected = c["id"].toString() == owner.sketchConstraintId;
                g.setColour(juce::Colour(0xf0101a20)); g.fillRoundedRectangle(bounds, 4.0f);
                g.setColour(selected ? selectedColour : colour.withAlpha(0.9f)); g.drawRoundedRectangle(bounds, 4.0f, selected ? 2.0f : 1.0f);
                g.setColour(selected ? selectedColour : colour); g.drawText(text, bounds.toNearestInt(), juce::Justification::centred, false);
                glyphChips.push_back({ c["id"].toString(), bounds });
            }
        }
    }
    juce::String constraintAtPixel(juce::Point<float> p) const
    {
        for (auto it = glyphChips.rbegin(); it != glyphChips.rend(); ++it) if (it->bounds.expanded(2.0f).contains(p)) return it->id;
        return {};
    }
