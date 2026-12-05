// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

#pragma once

// Explicit instantiation permits access to ESPHome members without patching the component.
#define EXPOSE_ESPHOME_MEMBER(Tag, Class, TypeName, Field)         \
  struct Tag {                                                   \
    using Type = TypeName Class::*;                               \
    friend Type member(Tag);                                      \
  };                                                            \
  template<Tag::Type Member> struct Tag##Access {                  \
    friend Tag::Type member(Tag) { return Member; }                \
  };                                                             \
  template struct Tag##Access<&Class::Field>
