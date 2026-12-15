#pragma once

#include "Engine/Core/Assert.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Error.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Reflection/EnumInfo.h"
#include "Engine/Core/Result.h"
#include "Engine/Reflection/FieldInfo.h"
#include "Engine/Reflection/StructInfo.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Reflection/Value.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>
#include <string_view>
#include <vector>

// The recursive operations behind FieldInfo, StructInfo, Value, RandomValueGenerator and JsonSchema: every walk over a
// reflected type (C++ object, Value or JSON) lives here once, so reading, writing and validating cannot disagree.
//
// Location convention: the validating walks report issues through a ValidationContext whose current pointer is the
// location of the value being walked, and descend with PushKey/PopKey. The JsonReaders they receive are views of the
// value only; their own pointers are not used for locating, so callers may pass readers whose pointer is "".

namespace Engine {

	class IFieldSchemaSource;

	namespace Detail {

		// The attorney through which Reflection's walks reach the private state of FieldInfo and StructInfo: a field's
		// back-reference to its declaring struct, and a struct's type-level validators without its field checks.
		struct ReflectionAccess
		{
			[[nodiscard]] static const StructInfo* GetOwner(const FieldInfo& field) { return field.m_Owner; }
			static void SetOwner(FieldInfo& field, const StructInfo* owner) { field.m_Owner = owner; }

			static void RunValidators(const StructInfo& type, const void* object, ValidationContext& context)
			{
				for (const Scope<StructValidator>& validator : type.m_Validators)
					(*validator)(object, context);
			}
		};

	}

	namespace Utils {

		// How a walk treats Variant values whose resolved schema they do not match (ADR 0006 decision 6): reads keep them and
		// warn with REFLECTION_VARIANT_MISMATCH, writes and validation of in-memory data report the schema's errors. An
		// unresolvable value is a REFLECTION_VARIANT_UNRESOLVED warning either way.
		enum class VariantPolicy : uint8_t
		{
			Read,
			Write
		};

		// How many resolved Variant values one value may nest inside each other. A resolved schema may itself hold Variant
		// values (an AddComponent override's Script.Fields), and every level costs a full read walk on the stack, so a file
		// must not choose the depth. Legitimate data nests two or three levels.
		inline constexpr uint32_t MaxVariantNesting = 16;

		struct WalkContext
		{
			ValidationContext* Validation = nullptr; // required
			const IFieldSchemaSource* Schemas = nullptr;
			VariantPolicy Policy = VariantPolicy::Write;
			uint32_t VariantDepth = 0; // resolved Variant values around the value being walked
			// The value being walked is (inside) a merge patch read through a StructInfo::GetPatchField: its structs are
			// partial, so their type-level validators do not run (the write that applies the patch runs them).
			bool MergePatch = false;
		};

		// --- JSON and type helpers

		// The nesting depth of `value` (a scalar is 0, "[]" is 1), computed without recursion.
		[[nodiscard]] size_t ComputeJsonDepth(const Json& value);

		// A Validation error located at `pointer`.
		[[nodiscard]] Error MakeLocatedValidationError(std::string pointer, std::string message);

		// `error` with `prefix` put in front of its JSON pointer (an unset pointer counts as "").
		[[nodiscard]] Error PrependPointer(Error error, std::string_view prefix);

		// Adds `error` to `validation` as an Error issue whose pointer is the current pointer followed by the error's own
		// pointer (relative to the value that produced it), with its hint and the suggestions of its first issue.
		void AddErrorIssue(const Error& error, ValidationContext& validation);

		// True for Variant and for arrays and maps whose elements contain Variant values.
		[[nodiscard]] bool ContainsVariant(const TypeInfo& type);

		// The name used in "expected <type>" messages: the registry name of an enum or struct, the kind name otherwise.
		[[nodiscard]] std::string DescribeType(const TypeInfo& type);

		// The serialized field of `type` named `name` (stored, or schema-only in a schema struct; never virtual), or nullptr.
		[[nodiscard]] const FieldInfo* FindSerializedField(const StructInfo& type, std::string_view name);

		// Up to three serialized field names of `type` close to `name`.
		[[nodiscard]] std::vector<std::string> SuggestSerializedFieldNames(const StructInfo& type, std::string_view name);

		// --- Scalars (every kind for which IsScalarFieldType is true, Variant included)

		// The §6 spelling of a scalar Value of `type`. Errors carry pointers relative to the value ("/1" for the y of a
		// vector).
		[[nodiscard]] Result<Json> ScalarToJson(const Value& value, const TypeInfo& type);

		// The strict reading of a scalar of `type`. Errors are located in `reader`'s pointer frame.
		[[nodiscard]] Result<Value> ScalarFromJson(const JsonReader& reader, const TypeInfo& type);

		// Checks a scalar Value whose kind equals type.GetKind(): finite floats, the ranges of `meta` when it is not null,
		// unit quaternions, valid UTF-8 strings and enum values that name an enumerator. Variant values are checked by
		// CheckVariant.
		void CheckScalarValue(const Value& value, const TypeInfo& type, const FieldMeta* meta, ValidationContext& validation);

		// Errors for a JSON tree the canonical writer would reject (non-finite or out-of-float-range numbers, invalid UTF-8).
		void CheckWritableJson(const Json& value, ValidationContext& validation);

		// --- Values

		// ValueToJson: errors carry pointers relative to the value.
		[[nodiscard]] Result<Json> ConvertValueToJson(const Value& value, const TypeInfo& type);

		// ValueFromJson: errors are located in `reader`'s pointer frame.
		[[nodiscard]] Result<Value> ConvertJsonToValue(const JsonReader& reader, const TypeInfo& type);

		// --- Walks over C++ objects, Values and JSON

		// The canonical JSON of the object of `type` at `object`. Errors carry pointers relative to the object.
		[[nodiscard]] Result<Json> ObjectToJson(const TypeInfo& type, const void* object);

		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3A): appends the hash stream of the object
		// of `type` at `object` to `bytes`, little endian: Bool 1 byte; Int32 and UInt32 4; Float and every float of Vec2, Vec3,
		// Vec4, Quat (x, y, z, w), Color3 and Color4 as their bit patterns (-0 kept); Bool3 3 bytes; Enum its underlying value as
		// 8 bytes; String a u32 length and its bytes; EntityRef and AssetRef the 8 bytes of their UUID; Array a u32 count and
		// its elements; Map a u32 count and each key (length-prefixed) and value in key order; Struct its hash plan
		// (StructInfo::AppendHashBytes); Variant its canonical minified JSON text, length-prefixed. Errors: Validation for a
		// non-finite float, carrying a pointer relative to the value, or a Variant JsonWriter cannot write.
		[[nodiscard]] Status AppendHashBytes(const TypeInfo& type, const void* object, std::vector<std::byte>& bytes);

		// The hash stream's appenders (M71, the W71.2 review): each value appended whole, its bytes as the platform stores
		// them, which is the stream's little-endian order on every supported platform (§16).
		static_assert(std::endian::native == std::endian::little, "the hash streams append values' bytes as stored: little endian");

		inline void AppendHashRaw(std::vector<std::byte>& bytes, const void* data, size_t size)
		{
			const std::byte* first = static_cast<const std::byte*>(data);
			bytes.insert(bytes.end(), first, first + size);
		}

		inline void AppendHashU32(std::vector<std::byte>& bytes, uint32_t value)
		{
			AppendHashRaw(bytes, &value, sizeof(value));
		}

		// A u32 byte length, then the bytes.
		inline void AppendHashText(std::vector<std::byte>& bytes, std::string_view text)
		{
			AppendHashU32(bytes, static_cast<uint32_t>(text.size()));
			AppendHashRaw(bytes, text.data(), text.size());
		}

		// The kinds WriteHashScalar and AppendHashScalar write: every kind but String, Array, Map, Struct and Variant.
		[[nodiscard]] constexpr bool IsHashScalarKind(FieldType kind)
		{
			return kind != FieldType::String && kind != FieldType::Array && kind != FieldType::Map && kind != FieldType::Struct
				&& kind != FieldType::Variant;
		}

		// The most bytes one scalar of the hash stream takes (a Vec4, Color4 or Quat: four floats).
		inline constexpr size_t MaxHashScalarBytes = 16;
		// What WriteHashScalar returns for a value the serializer refuses too: a non-finite float, or (M71, the W71.1 review's
		// follow-up) an Enum value that names no enumerator, which ObjectToJson cannot write by name.
		inline constexpr size_t HashScalarRefused = SIZE_MAX;

		// The floats of a float kind (Float, Vec2 to Vec4, Quat, Color3, Color4) at `object` in the stream's order (a
		// quaternion as x, y, z, w) in `values`, and their count; 0 for another kind.
		[[nodiscard]] inline size_t ReadHashFloats(FieldType kind, const void* object, std::array<float, 4>& values)
		{
			switch (kind)
			{
				case FieldType::Float:
					values = { *static_cast<const float*>(object), 0.0f, 0.0f, 0.0f };
					return 1;
				case FieldType::Vec2:
				{
					const glm::vec2& value = *static_cast<const glm::vec2*>(object);
					values = { value.x, value.y, 0.0f, 0.0f };
					return 2;
				}
				case FieldType::Vec3:
				case FieldType::Color3:
				{
					const glm::vec3& value = *static_cast<const glm::vec3*>(object);
					values = { value.x, value.y, value.z, 0.0f };
					return 3;
				}
				case FieldType::Vec4:
				case FieldType::Color4:
				{
					const glm::vec4& value = *static_cast<const glm::vec4*>(object);
					values = { value.x, value.y, value.z, value.w };
					return 4;
				}
				case FieldType::Quat:
				{
					const glm::quat& value = *static_cast<const glm::quat*>(object);
					values = { value.x, value.y, value.z, value.w };
					return 4;
				}
				default:
					return 0;
			}
		}

		// Writes the bit patterns of the floats of a float kind at `object` to `out`, or returns HashScalarNotFinite for a
		// non-finite one.
		[[nodiscard]] inline size_t WriteHashFloats(FieldType kind, const void* object, std::byte* out)
		{
			std::array<float, 4> values{};
			const size_t count = ReadHashFloats(kind, object, values);
			for (size_t i = 0; i < count; ++i)
			{
				if (!std::isfinite(values[i]))
					return HashScalarRefused;
			}
			std::memcpy(out, values.data(), count * sizeof(float));
			return count * sizeof(float);
		}

		// Writes the hash bytes of the scalar of kind `kind` (IsHashScalarKind) at `object`, of `type`, to `out` (room for
		// MaxHashScalarBytes) as AppendHashBytes writes them, and returns their count, or HashScalarRefused for a non-finite
		// float or an Enum value that names no enumerator of `type`'s (AppendHashScalar locates either): read in place, an
		// Enum and an AssetRef through ReadEnumValue and ReadAssetHandle (no Value), the Enum's value looked up in its
		// EnumInfo's entries, no Status and no allocation. Inline, so StructInfo::AppendHashBytes switches on a plan step's
		// kind in its own loop and gathers a run of scalars before one append.
		[[nodiscard]] inline size_t WriteHashScalar(FieldType kind, const TypeInfo& type, const void* object, std::byte* out)
		{
			const TypeOps& ops = type.GetOps();
			switch (kind)
			{
				case FieldType::Bool:
					out[0] = static_cast<std::byte>(*static_cast<const bool*>(object) ? 1 : 0);
					return 1;
				case FieldType::Int32:
				case FieldType::UInt32:
					std::memcpy(out, object, sizeof(uint32_t));
					return sizeof(uint32_t);
				case FieldType::Float:
				case FieldType::Vec2:
				case FieldType::Vec3:
				case FieldType::Color3:
				case FieldType::Vec4:
				case FieldType::Color4:
				case FieldType::Quat:
					return WriteHashFloats(kind, object, out);
				case FieldType::Bool3:
				{
					const glm::bvec3& value = *static_cast<const glm::bvec3*>(object);
					out[0] = static_cast<std::byte>(value.x ? 1 : 0);
					out[1] = static_cast<std::byte>(value.y ? 1 : 0);
					out[2] = static_cast<std::byte>(value.z ? 1 : 0);
					return 3;
				}
				case FieldType::EntityRef:
				{
					const uint64_t id = static_cast<const UUID*>(object)->GetValue();
					std::memcpy(out, &id, sizeof(id));
					return sizeof(id);
				}
				case FieldType::AssetRef:
				{
					const uint64_t handle = (ops.ReadAssetHandle != nullptr ? ops.ReadAssetHandle(object) : ops.Read(object).AsUUID()).GetValue();
					std::memcpy(out, &handle, sizeof(handle));
					return sizeof(handle);
				}
				case FieldType::Enum:
				{
					const int64_t value = ops.ReadEnumValue != nullptr ? ops.ReadEnumValue(object) : ops.Read(object).AsEnum();
					if (const EnumInfo* names = type.GetEnum(); names != nullptr && names->FindByValue(value) == nullptr)
						return HashScalarRefused;
					std::memcpy(out, &value, sizeof(value));
					return sizeof(value);
				}
				case FieldType::String:
				case FieldType::Array:
				case FieldType::Map:
				case FieldType::Struct:
				case FieldType::Variant:
					break;
			}
			ENGINE_CORE_ASSERT(false, "WriteHashScalar of a kind the general walk writes");
			return 0;
		}

		// Appends the hash bytes of the scalar of kind `kind` (IsHashScalarKind) at `object` of `type` (WriteHashScalar's).
		// Errors: Validation "must be finite" for a non-finite float, located at its index ("/1"), or at the value itself for
		// a single float, as AppendHashBytes'; Validation "<Enum> has no enumerator with value <v>" at the value for an Enum
		// value that names none, as ObjectToJson refuses it.
		[[nodiscard]] inline Status AppendHashScalar(FieldType kind, const TypeInfo& type, const void* object, std::vector<std::byte>& bytes)
		{
			std::array<std::byte, MaxHashScalarBytes> scalar{};
			const size_t written = WriteHashScalar(kind, type, object, scalar.data());
			if (written != HashScalarRefused)
			{
				AppendHashRaw(bytes, scalar.data(), written);
				return {};
			}
			if (kind == FieldType::Enum)
			{
				const TypeOps& ops = type.GetOps();
				const int64_t value = ops.ReadEnumValue != nullptr ? ops.ReadEnumValue(object) : ops.Read(object).AsEnum();
				return std::unexpected(MakeLocatedValidationError({}, std::format("{} has no enumerator with value {}", type.GetName(), value)));
			}
			std::array<float, 4> values{};
			const size_t count = ReadHashFloats(kind, object, values);
			size_t index = 0;
			while (index + 1 < count && std::isfinite(values[index]))
				++index;
			return std::unexpected(MakeLocatedValidationError(count == 1 ? std::string() : JsonReader::AppendPointer("", index), "must be finite"));
		}

		// The Value of the object of `type` at `object` (composites element by element; structs list their stored fields).
		[[nodiscard]] Value ObjectToValue(const TypeInfo& type, const void* object);

		// Writes a Value that passed ValidateValue into the object of `type` at `object`. A Struct value resets the object to
		// its default first, so members the value does not list take their default values.
		void ValueToObject(const TypeInfo& type, const Value& value, void* object);

		// Reads (object not null) or validates (object null) the JSON value of `type` held by `field` or by one of its
		// containers: its spelling, `field`'s metadata when `applyMeta`, Variant values through `field`'s resolver with
		// `owner` (whose Key the walk replaces for map values), nested structs with their fields and type-level validators.
		// It writes what it read without error; callers that need atomicity read into a copy.
		void ReadJson(const TypeInfo& type, const FieldInfo& field, bool applyMeta, const JsonReader& reader, void* object,
			const ResolveContext& owner, WalkContext& walk);

		// ReadJson for a struct object: every serialized field present in `reader` (which must be an object), unknown members
		// as REFLECTION_UNKNOWN_FIELD warnings, then the type-level validators when nothing failed. With `object` null a
		// struct with C++ storage is read into a scratch object, so its validators still run.
		void ReadStructJson(const StructInfo& type, const JsonReader& reader, void* object, WalkContext& walk);

		// Validates the object of `type` at `object` held by `field` or by one of its containers.
		void ValidateObject(const TypeInfo& type, const FieldInfo& field, bool applyMeta, const void* object, const ResolveContext& owner,
			WalkContext& walk);

		// Validates every stored field of a struct object, then runs its type-level validators when the fields passed.
		void ValidateStructObject(const StructInfo& type, const void* object, WalkContext& walk);

		// Validates a Value of `type` held by `field` or by one of its containers.
		void ValidateValue(const TypeInfo& type, const FieldInfo& field, bool applyMeta, const Value& value, const ResolveContext& owner,
			WalkContext& walk);

		// Checks a Variant value held by `field`: that the canonical writer accepts it, then its resolved schema per
		// walk.Policy. `resolve` is the complete resolution context (owner and key).
		void CheckVariant(const FieldInfo& field, const JsonReader& reader, const ResolveContext& resolve, WalkContext& walk);

		// The context a value is checked with against its resolved schema `schema`: no owner object or JSON, the schema's
		// declaring struct as OwnerType, no key (FieldInfo.h, ResolveContext).
		[[nodiscard]] ResolveContext MakeResolvedSchemaContext(const FieldInfo& schema, const ResolveContext& resolve);

		// RFC 7386 MergePatch(target, patch) guided by `type`: struct members and map entries merge recursively, and a value
		// of Variant type is replaced whole even when both sides are objects (StructInfo::ApplyMergePatch).
		[[nodiscard]] Json MergePatchForType(const TypeInfo& type, const Json& target, const Json& patch);

	}

}
