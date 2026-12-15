// Production component checks: synthetic JUCE events, not native pointer automation.
bool runSketchToolboxCheck(juce::var& report)
{
    using namespace djehuti::cad;
    juce::Array<juce::var> checks;int failures=0;juce::String error;
    const auto check=[&](bool ok,const juce::String& name){auto* v=new juce::DynamicObject();v->setProperty("name",name);v->setProperty("ok",ok);checks.add(v);if(!ok)++failures;};
    auto service=std::make_shared<CadCommandService>();juce::String sketch,line;
    check(service->createSketch("XY",0,sketch,error)&&service->addSketchLine(sketch,0,0,20,10,line,error),"Create representative sketch");
    CadWorkspacePanel panel(service);panel.setSize(1500,950);panel.refreshFromDocument(true);panel.enterSketch(sketch);panel.selectSketchEntity(line,false);panel.handleUpdateNowIfNeeded();
    auto& drawing=*panel.sketchPalette;auto& selection=*panel.selectionPalette;
    const auto event=[](juce::Component& c,juce::Point<float> p,int mods,juce::Point<float> down){return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(),p,juce::ModifierKeys(mods),1,0,0,0,0,&c,&c,juce::Time::getCurrentTime(),down,juce::Time::getCurrentTime(),1,true);};
    const juce::StringArray keys{"sketchSelect","sketchBox","sketchCircleSelect","sketchFreehand","sketchMultiple","sketchCopy","sketchPaste","sketchRotate","sketchMirror","sketchSplit","ellipse","sketchPoint","sketchArc","sketchPolygon","sketchSlot","sketchSpline"};
    // Verify real buttons retain their command identity, tooltip and compact bounds.
    for(const auto& key:keys){juce::Button* found=nullptr;for(auto* c:selection.getChildren())if(c->getName()==key)found=dynamic_cast<juce::Button*>(c);check(found&&found->isVisible()&&found->getTooltip().isNotEmpty()&&found->getWidth()<=48,"Icon and tooltip: "+key);}
    const auto actualCommand=selection.command;juce::String invoked;
    selection.command=[&](const juce::String& key){invoked=key;};
    selection.refresh([](const auto&){return true;},[](const auto&){return false;});
    for(const auto& key:keys){invoked.clear();check(selection.invoke(key)&&invoked==key,"Icon dispatch: "+key);}
    selection.command=actualCommand;
    panel.executeUiCommand("sketchRotate");panel.handleUpdateNowIfNeeded();
    const auto active=panel.sketchCanvas->tool();const auto selected=panel.sketchSelection;const auto revision=service->document().revision();
    const auto dimensions=selection.getBounds();
    juce::Button* collapse=nullptr;for(auto* c:selection.getChildren())if(auto* b=dynamic_cast<juce::Button*>(c))if(b->getTitle()=="Collapse toolbox")collapse=b;
    check(collapse!=nullptr,"Header has a labelled collapse control");if(collapse)collapse->onClick();
    check(selection.isVisible()&&selection.isCollapsed()&&selection.getWidth()==36&&selection.getHeight()==36,"Collapse leaves a compact visible launcher");
    check(!drawing.isCollapsed(),"Toolboxes collapse independently");
    selection.mouseDown(event(selection,{16,16},juce::ModifierKeys::leftButtonModifier,{16,16}));selection.mouseUp(event(selection,{16,16},0,{16,16}));
    check(!selection.isCollapsed()&&selection.getBounds()==dimensions,"Launcher click restores dimensions and floating position");
    check(panel.sketchCanvas->tool()==active&&panel.sketchSelection==selected&&service->document().revision()==revision,"Active tool, selection and document survive collapse");
    drawing.restore(juce::JSON::parse(R"({"visible":true,"docked":false,"x":140,"y":30,"symmetryExpanded":true})"));
    const auto expanded=drawing.getBounds();drawing.toggleCollapsed();check((bool)drawing.state()["symmetryExpanded"],"Symmetry settings survive collapse");drawing.toggleCollapsed();
    check(drawing.getBounds()==expanded,"Expanded symmetry toolbox dimensions and position restore");
    selection.restore(juce::JSON::parse(R"({"visible":true,"docked":false,"x":170,"y":45,"collapsed":true})"));
    const auto oldPosition=selection.getPosition();selection.mouseDown(event(selection,{16,16},juce::ModifierKeys::leftButtonModifier,{16,16}));selection.mouseDrag(event(selection,{66,56},juce::ModifierKeys::leftButtonModifier,{16,16}));selection.mouseUp(event(selection,{66,56},0,{16,16}));
    check(selection.isCollapsed()&&!selection.isDocked()&&selection.getPosition()!=oldPosition,"Collapsed launcher drags without expanding");
    // Dock through the same header/launcher drag path used in the workspace.
    for(const auto& edge:juce::StringArray{"left","right","top","bottom"}){
        selection.restore(juce::JSON::parse(R"({"visible":true,"docked":false,"x":170,"y":45,"collapsed":true})"));
        auto area=panel.centre.getLocalBounds();panel.snapPalette->reserve(area);
        const juce::Point<int> target{edge=="left"?area.getX():edge=="right"?area.getRight()-36:area.getCentreX(),edge=="top"?area.getY():edge=="bottom"?area.getBottom()-36:area.getCentreY()};
        selection.mouseDown(event(selection,{16,16},juce::ModifierKeys::leftButtonModifier,{16,16}));selection.mouseDrag(event(selection,{46,46},juce::ModifierKeys::leftButtonModifier,{16,16}));selection.setTopLeftPosition(target);selection.mouseUp(event(selection,{46,46},0,{16,16}));
        check(selection.isDocked()&&selection.state()["edge"].toString()==edge&&selection.isCollapsed(),"Collapsed drag docks at "+edge);
        selection.toggleCollapsed();check(selection.isDocked()&&selection.isVisible()&&panel.centre.getLocalBounds().contains(selection.getBounds()),"Expanded toolbox stays accessible at "+edge);
        check(!selection.getBounds().intersects(panel.sketchCanvas->getBounds()),"Docked toolbox reserves canvas at "+edge);
    }
    selection.toggleCollapsed();const auto preferences=panel.viewState();
    {CadWorkspacePanel restored(service);restored.setSize(1500,950);restored.restoreViewState(preferences);restored.enterSketch(sketch);check(restored.selectionPalette->isCollapsed()&&restored.selectionPalette->isVisible()&&restored.selectionPalette->state()["edge"].toString()=="bottom","Collapse and edge survive workspace preference restoration");}
    panel.executeUiCommand("selectionToolbox");check(!selection.isVisible(),"View menu can intentionally hide Selection toolbox");panel.executeUiCommand("selectionToolbox");check(selection.isVisible(),"View menu restores Selection toolbox without restarting");
    selection.keyPressed(juce::KeyPress(juce::KeyPress::returnKey));check(!selection.isCollapsed(),"Keyboard expands collapsed launcher");
    panel.executeUiCommand("line");panel.handleUpdateNowIfNeeded();check(panel.uiToolActive("line"),"Existing drawing command remains active");
    {   // Advanced Sketching Order 2 tools, through the same canvas gesture path the API uses
        juce::String s2;service->createSketch("XY",0,s2,error);panel.enterSketch(s2);panel.handleUpdateNowIfNeeded();
        const auto gesture=[&](const char* phase,double x,double y){juce::String e2;auto* o=new juce::DynamicObject();o->setProperty("phase",phase);o->setProperty("x",x);o->setProperty("y",y);return panel.sketchCanvas->automateGesture(juce::var(o),e2);};
        const auto countOf=[&](const char* type){int n=0;if(const auto* sk=service->document().findSketch(s2))for(const auto& en:sk->entities)if(en.type==type)++n;return n;};
        panel.executeUiCommand("sketchPolygon");check(panel.sketchCanvas->tool()=="polygon"&&panel.uiToolActive("sketchPolygon"),"Polygon tool activates from its palette command");
        check(gesture("begin",0,0)&&gesture("commit",10,0)&&countOf("line")==6,"Polygon drag creates a hexagon (six lines)");
        panel.executeUiCommand("sketchSlot");check(panel.sketchCanvas->tool()=="slot","Slot tool activates from its palette command");
        check(gesture("begin",40,0)&&gesture("commit",70,0)&&countOf("arc")==2&&countOf("line")==8,"Slot drag creates two lines and two arcs");
        panel.executeUiCommand("sketchPoint");check(gesture("click",5,5)&&countOf("point")==1,"Point tool places a point on click");
        panel.executeUiCommand("sketchArc");check(gesture("click",100,0)&&gesture("click",90,10)&&countOf("arc")==2,"Arc waits for three picks");
        check(gesture("click",97,7)&&countOf("arc")==3,"and the third pick completes it");
        panel.executeUiCommand("sketchSpline");check(gesture("click",120,0)&&gesture("click",130,8)&&gesture("click",145,2)&&countOf("spline")==0,"Spline collects fit points without creating anything yet");
        check(gesture("finish",0,0)&&countOf("spline")==1,"and Finish creates the spline");
        check(service->undo(error)&&countOf("spline")==0&&service->redo(error)&&countOf("spline")==1,"Each new tool's result is one undo step");
        panel.executeUiCommand("sketchSelect");panel.handleUpdateNowIfNeeded();
        panel.finishSketch();panel.handleUpdateNowIfNeeded();
        // Create Sketch on a free plane, through the task form
        const auto before=service->document().sketchData().size();
        const auto act=[&](const char* action,const char* key,const char* value){auto* o=new juce::DynamicObject();o->setProperty("action",action);o->setProperty(std::string(action)=="click"?"button":"field",key);if(value)o->setProperty("value",value);return panel.automation(juce::var(o));};
        panel.executeUiCommand("sketch");panel.handleUpdateNowIfNeeded();
        act("click","planeFREE",nullptr);panel.handleUpdateNowIfNeeded();act("set","planeOz","50");act("set","planeRx","90");act("click","apply",nullptr);panel.handleUpdateNowIfNeeded();
        const auto& all=service->document().sketchData();
        const auto* placed=all.size()==before+1?&all.back():nullptr;
        check(placed!=nullptr&&placed->plane=="CUSTOM"&&std::abs(placed->frame[2]-50.0)<1e-9,"Create Sketch on a free plane places it from the task form");
        if(placed!=nullptr){const auto info=service->document().sketchPlaneInfo(placed->id);check(std::abs((double)info["normal"][1]+1.0)<1e-9&&!(bool)info["associative"],"and a 90 degree turn about X points its normal along -Y, not associative");}
        panel.finishSketch();panel.enterSketch(sketch);panel.handleUpdateNowIfNeeded();
    }
    {   // Order 3: geometric constraints through the panel (pick, apply, glyphs, select, inspect, delete, undo)
        juce::String s3,la,lb,lc,cid;service->createSketch("XY",0,s3,error);panel.enterSketch(s3);panel.handleUpdateNowIfNeeded();
        service->addSketchLine(s3,0,0,10,0,la,error);service->addSketchLine(s3,0,5,8,9,lb,error);service->addSketchLine(s3,20,0,25,3,lc,error);
        panel.refreshFromDocument(true);panel.handleUpdateNowIfNeeded();
        const auto act=[&](const char* action,const char* key,const char* value){auto* o=new juce::DynamicObject();o->setProperty("action",action);o->setProperty(std::string(action)=="click"?"button":"field",key);if(value)o->setProperty("value",value);return panel.automation(juce::var(o));};
        const auto countType=[&](const char* type){int n=0;for(const auto& c:service->document().findSketch(s3)->constraints)if(c.type==type)++n;return n;};
        const auto render=[&]{panel.createComponentSnapshot(panel.getLocalBounds());};
        panel.sketchCanvas->setTool("select");panel.handleUpdateNowIfNeeded();
        act("click","relation_parallel",nullptr);panel.handleUpdateNowIfNeeded();
        check(countType("parallel")==0&&panel.sketchConstraintId.isEmpty(),"A relation with nothing picked adds nothing (the panel says what to pick)");
        panel.selectSketchEntity(la,false);panel.selectSketchEntity(lb,true);panel.handleUpdateNowIfNeeded();
        act("click","relation_parallel",nullptr);panel.handleUpdateNowIfNeeded();
        const auto parallelId=panel.sketchConstraintId;
        check(countType("parallel")==1&&parallelId.isNotEmpty(),"Pick two lines, press Parallel: the constraint is created and selected");
        render();
        check(panel.sketchCanvas->glyphChips.size()>=2,"Its glyph is drawn on both lines");
        check(panel.sketchEntityId.isEmpty()&&panel.sketchPicks.isEmpty(),"and the geometry picks are released");
        panel.selectSketchEntity(la,false);panel.selectSketchVertex(lb+":p1");panel.selectSketchEntity(la,true);panel.handleUpdateNowIfNeeded();
        act("click","relation_midpoint",nullptr);panel.handleUpdateNowIfNeeded();
        {const auto* sk=service->document().findSketch(s3);double x=-1,y=-1;for(const auto& e:sk->entities)if(e.id==lb){x=e.x1;y=e.y1;}check(countType("midpoint")==1&&std::abs(x-5.0)<1e-6&&std::abs(y)<1e-6,"A picked vertex and a line give Midpoint (the vertex moves to the middle)");}
        panel.selectSketchEntity(lc,false);panel.handleUpdateNowIfNeeded();
        act("set","relAngle","40");act("click","relation_angle",nullptr);panel.handleUpdateNowIfNeeded();
        {const auto* sk=service->document().findSketch(s3);double a=0;for(const auto& e:sk->entities)if(e.id==lc)a=std::atan2(e.y2-e.y1,e.x2-e.x1)*180.0/juce::MathConstants<double>::pi;check(countType("angle")==1&&std::abs(a-40.0)<1e-6,"Angle takes the value typed in the panel");}
        const auto angleId=panel.sketchConstraintId;
        check(act("click",("constraint_"+angleId).toRawUTF8(),nullptr).isObject()&&panel.sketchConstraintId==angleId,"A constraint row in the list selects it");
        act("set","constraintEdit","75");act("click","constraintApply",nullptr);panel.handleUpdateNowIfNeeded();
        {const auto* sk=service->document().findSketch(s3);double a=0;for(const auto& e:sk->entities)if(e.id==lc)a=std::atan2(e.y2-e.y1,e.x2-e.x1)*180.0/juce::MathConstants<double>::pi;check(std::abs(a-75.0)<1e-6,"The selected constraint's value is edited in the panel");}
        const auto before=service->document().findSketch(s3)->entities.size();
        const auto count=service->document().findSketch(s3)->constraints.size();
        check(panel.handleSketchKey(juce::KeyPress(juce::KeyPress::deleteKey))&&service->document().findSketch(s3)->constraints.size()==count-1&&service->document().findSketch(s3)->entities.size()==before,"Delete removes the selected constraint and no geometry");
        check(service->undo(error)&&service->document().findSketch(s3)->constraints.size()==count,"and Undo restores it");
        panel.selectSketchConstraint(parallelId);panel.handleUpdateNowIfNeeded();render();
        check(panel.sketchCanvas->selectedConstraintEntities.count(la)==1&&panel.sketchCanvas->selectedConstraintEntities.count(lb)==1,"A selected constraint highlights the geometry it acts on");
        act("click","constraintDelete",nullptr);panel.handleUpdateNowIfNeeded();
        check(countType("parallel")==0,"Delete constraint button");
        panel.finishSketch();panel.enterSketch(sketch);panel.handleUpdateNowIfNeeded();
    }
    const auto folder=juce::File::getCurrentWorkingDirectory().getChildFile("build/sketch-toolbox-check");folder.createDirectory();
    drawing.restore(juce::JSON::parse(R"({"visible":true,"docked":true})"));selection.restore(juce::JSON::parse(R"({"visible":true,"docked":true,"edge":"right"})"));panel.sketchCanvas->fitToContent();
    const auto capture=[&](const juce::String& name){const auto image=panel.createComponentSnapshot(panel.getLocalBounds());if(auto stream=folder.getChildFile(name).createOutputStream()){stream->setPosition(0);stream->truncate();juce::PNGImageFormat().writeImageToStream(image,*stream);}};
    capture("expanded.png");drawing.toggleCollapsed();selection.toggleCollapsed();capture("collapsed.png");
    auto* result=new juce::DynamicObject();result->setProperty("ok",failures==0);result->setProperty("passed",checks.size()-failures);result->setProperty("failed",failures);result->setProperty("checks",checks);report=result;return failures==0;
}
