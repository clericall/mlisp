#pragma once

#include "IMemory.h"

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace il2cpp {

struct Il2CppType {
    uint8_t     type;
    uint8_t     flags;
    uint16_t    typeIndex;
};

struct Il2CppImage {
    uint32_t    name;
    uint32_t    assemblyName;
    uint32_t    scope;
    uint32_t    token;
    uint32_t    genericContainerIndex;
    uint32_t    customAttributeIndex;
    uint32_t    entryPointIndex;
    uint32_t    definition;
};

struct Il2CppAssembly {
    uint32_t    name;
    uint32_t    parentAssembly;
    uint32_t    image;
    uint32_t    scopingCount;
    uint32_t    scoping;
    uint32_t    token;
    uint32_t    customAttributeIndex;
    uint32_t    astGenericContainer;
    uint32_t    adapterFunctionData;
    uint32_t    proxyImplementation;
};

struct Il2CppMetadataRegistration {
    uint64_t    globalMetadataHash;
    uint32_t    metadataUsagePairsCount;
    uint32_t    metadataUsagePairs;
    uint32_t    fieldMetadataTypesCount;
    uint32_t    fieldMetadataTypes;
    uint32_t    parameterMetadataCount;
    uint32_t    parameterMetadata;
    uint32_t    methodMetadataCount;
    uint32_t    methodMetadata;
    uint32_t    propertyMetadataCount;
    uint32_t    propertyMetadata;
    uint32_t    fieldMetadataCount;
    uint32_t    fieldMetadata;
    uint32_t    genericParameterCount;
    uint32_t    genericParameter;
    uint32_t    genericInstanceCount;
    uint32_t    genericInstance;
    uint32_t    genericClassCount;
    uint32_t    genericClass;
    uint32_t    dynamicClassCount;
    uint32_t    dynamicClass;
    uint32_t    dynamicInvokeCount;
    uint32_t    dynamicInvoke;
    uint32_t    interfacesCount;
    uint32_t    interfaces;
    uint32_t    vtableCount;
    uint32_t    vtable;
    uint32_t    interfaceOffsetCount;
    uint32_t    interfaceOffset;
    uint32_t    typeDefinitionsCount;
    uint32_t    typeDefinitions;
    uint32_t    metadataUsagesCount;
    uint32_t    metadataUsages;
};

struct Il2CppTypeDefinition {
    uint32_t    flags;
    uint32_t    token;
    uint32_t    parentIndex;
    uint32_t    name;
    uint32_t    namespace_;
    uint32_t    byvalType;
    uint32_t    byrefType;
    uint32_t    size;
    uint32_t    pointerExtraFields;
    uint32_t    fieldCount;
    uint32_t    fields;
    uint32_t    propertyCount;
    uint32_t    properties;
    uint32_t    methodCount;
    uint32_t    methods;
    uint32_t    eventCount;
    uint32_t    events;
    uint32_t    nestedTypeCount;
    uint32_t    nestedTypes;
    uint32_t    implementedInterfacesCount;
    uint32_t    implementedInterfaces;
    uint32_t    interfaceOffsetsCount;
    uint32_t    interfaceOffsets;
    uint32_t    staticFieldsCount;
    uint32_t    staticFields;
    uint32_t    threadStaticFieldsCount;
    uint32_t    threadStaticFields;
    uint32_t    genericContainerIndex;
    uint32_t    classIndex;
    uint32_t    covariantTypeModifiers;
    uint32_t    nonLazyTypes;
    uint32_t    cctorWaitBuildingType;
    uint32_t    cctorComplete;
    uint32_t    cachingType;
};

struct Il2CppField {
    uint32_t    name;
    uint32_t    type;
    uint32_t    defaultValueIndex;
    uint32_t    defaultValue;
    uint32_t    marshaledName;
    uint32_t    marshalSpecIndex;
    uint32_t    slot;
    uint32_t    token;
    uint32_t    fieldAttributes;
};

struct Il2CppMethod {
    uint32_t    name;
    uint32_t    klass;
    uint32_t    returnType;
    uint32_t    params;
    uint32_t    relativeVirtualAddress;
    uint32_t    codeIndex;
    uint32_t    genericContainerIndex;
    uint32_t    token;
    uint32_t    methodAttributes;
    uint32_t    flags;
    uint32_t    ifMetadata;
    uint32_t    registerMask;
    uint32_t    tokenIndex;
};

struct Il2CppString {
    uint32_t    length;
    uint32_t    chars;
};

inline std::string getString(uint64_t addr, mem::IMemory& reader) {
    Il2CppString s;
    if (!reader.ReadRaw(addr, &s, sizeof s)) return "";
    if (s.length == 0 || s.chars == 0) return "";
    std::string buf((size_t)s.length * 2 + 2, '\0');
    if (!reader.ReadRaw(s.chars, &buf[0], (size_t)(s.length * 2 + 2))) return "";
    return buf;
}

}  // namespace il2cpp
