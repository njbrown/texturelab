export {
    parseTexture,
    supportedNodes,
    getVariable,
    setVariable,
    resetVariables,
    applyPreset,
    libraryForVersion,
    TextureParseError,
    TEXTURE_CHANNELS,
    type TextureDocument,
    type TextureConnection,
    type TextureChannel,
    type ChannelRef,
    type LibraryVersion,
    type ParseOptions,
} from "./document.js";
export {
    createRuntime,
    TextureRuntime,
    EvaluationResult,
    ContextLostError,
    type ContextLossInfo,
    type RuntimeOptions,
    type EvaluateOptions,
    type EvaluateProgress,
    type EvaluationWarning,
    type WarningKind,
    type ChannelPixels,
    type TextureMaps,
} from "./runtime.js";
export {
    GraphInstanceNode,
    GraphTextures,
    flattenInstances,
    TEXTURE_INSTANCE_TYPE,
    MAX_NESTING_DEPTH,
    MAX_EXPANDED_NODES,
    type GraphTexture,
    type GraphInterface,
} from "./graphinstance.js";
export {
    parseProject,
    isPackage,
    KNOWN_FEATURES,
    PACKAGE_FORMAT_VERSION,
    PACKAGE_MIME_TYPE,
    DEFAULT_PACKAGE_LIMITS,
    type TextureProject,
    type PackageAsset,
    type PackageLimits,
    type ProjectParseOptions,
} from "./package.js";
export type { RenderTargetFormat } from "./gl/context.js";
export {
    parseShaderDefinition,
    validateShaderDefinition,
    shaderDeclarations,
    lintShaderCode,
    loadShaderTexture,
    isValidShaderIdentifier,
    isReservedShaderName,
    shaderUniformVectors,
    shaderSamplers,
    ShaderInstanceNode,
    SHADER_INSTANCE_TYPE,
    SHADER_LIMITS,
    type ShaderDefinition,
    type ShaderPort,
    type ShaderParam,
    type ShaderProblem,
    type ShaderTexture,
} from "./shader.js";
export { TextureNode, MultiPassNode } from "./node.js";
export { GraphInputNode, GRAPH_INPUT_TYPE, GRAPH_INPUT_KINDS, type GraphInputKind } from "./graphinput.js";
export * from "./props.js";
export { Gradient, type GradientPoint } from "./gradient.js";
export { Curve, type CurvePoint } from "./curve.js";
export { QColor, type Color } from "./color.js";
export {
    accepts as variableAcceptsProp,
    clampValue as clampVariableValue,
    sanitizeName as sanitizeVariableName,
    type TextureVariable,
    type VariableType,
    type VariableValue,
    type VariableLink,
    type EnumOption,
    type VariablePreset,
} from "./variables.js";

/** Library versions this runtime can render. */
export const SUPPORTED_LIBRARY_VERSIONS = ["v1", "v2", "v3", "v4"] as const;
