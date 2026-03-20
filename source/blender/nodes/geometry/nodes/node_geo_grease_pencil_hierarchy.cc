/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include <algorithm>

#include "BKE_grease_pencil.hh"

#include "node_geometry_util.hh"

namespace blender::nodes::node_geo_grease_pencil_hierarchy_cc {

static void node_declare(NodeDeclarationBuilder &b)
{
  b.add_input<decl::Geometry>("Grease Pencil")
      .supported_type(bke::GeometryComponent::Type::GreasePencil)
      .description(
          "Grease Pencil geometry containing flat hierarchy attributes (layerID/parentID)");
  b.add_output<decl::Geometry>("Grease Pencil").propagate_all();
}

static void node_geo_exec(GeoNodeExecParams params)
{
  GeometrySet geometry_set = params.extract_input<GeometrySet>("Grease Pencil");
  GreasePencil *grease_pencil = geometry_set.get_grease_pencil_for_write();
  if (!grease_pencil) {
    params.set_default_remaining_outputs();
    return;
  }

  /* TODO: Build automatic layer hierarchy from layer_ids and parent_ids attributes. */

  params.set_output("Grease Pencil", std::move(geometry_set));
}

static void node_register()
{
  static bke::bNodeType ntype;

  geo_node_type_base(&ntype, "GeometryNodeGreasePencilHierarchy", GEO_NODE_GREASE_PENCIL_HIERARCHY);
  ntype.ui_name = "Layered Grease Pencil Hierarchy";
  ntype.ui_description =
      "Convert a flat Grease Pencil layer schema to hierarchical Grease Pencil by enforcing"
      " layer properties from attributes";
  ntype.enum_name_legacy = "GREASE_PENCIL_HIERARCHY";
  ntype.nclass = NODE_CLASS_GEOMETRY;
  ntype.geometry_node_execute = node_geo_exec;
  ntype.declare = node_declare;
  bke::node_type_size(ntype, 170, 100, 320);

  bke::node_register_type(ntype);
}
NOD_REGISTER_NODE(node_register)

}  // namespace blender::nodes::node_geo_grease_pencil_hierarchy_cc
