#pragma once

#include "graft/dom.hpp"
#include "graft/node.hpp"

struct DirectivesProps {
  graft::DomNodeId overlay_host;
};

graft::Node directives_app(DirectivesProps props);
void prepare_directives_example();
