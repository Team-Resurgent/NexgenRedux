#include "base/math.h"
#include "script/bind.h"
#include "script/script_host.h"

#include <math.h>
#include <stddef.h>

namespace nx
{
    namespace
    {
        Vec2 scaleVec2(float s, const Vec2& v)
        {
            return v * s;
        }

        Vec3 scaleVec3(float s, const Vec3& v)
        {
            return v * s;
        }

        Vec2& addVec2(const Vec2& o, Vec2& v) { return v = v + o; }
        float lengthVec2(const Vec2& v) { return sqrtf(v.x * v.x + v.y * v.y); }
        Vec2 normalizedVec2(const Vec2& v)
        {
            const float far = sqrtf(v.x * v.x + v.y * v.y);
            return far > 1e-8f ? Vec2(v.x / far, v.y / far) : Vec2();
        }
        float crossVec2(const Vec2& o, const Vec2& v) { return v.x * o.y - v.y * o.x; }
        float distanceVec2(const Vec2& o, const Vec2& v) { return lengthVec2(v - o); }
        float angleVec2(const Vec2& v) { return atan2f(v.y, v.x) * 57.2957795f; }
        Vec2 rotatedVec2(float degrees, const Vec2& v)
        {
            const float c = cosf(degrees * 0.0174532925f), s = sinf(degrees * 0.0174532925f);
            return Vec2(v.x * c - v.y * s, v.x * s + v.y * c);
        }
        Vec2 perpendicularVec2(const Vec2& v) { return Vec2(-v.y, v.x); }
        Vec2& subtractVec2(const Vec2& o, Vec2& v) { return v = v - o; }
        Vec2& multiplyVec2(float s, Vec2& v) { return v = v * s; }
        Vec3& addVec3(const Vec3& o, Vec3& v) { return v = v + o; }
        Vec3& subtractVec3(const Vec3& o, Vec3& v) { return v = v - o; }
        Vec3& multiplyVec3(float s, Vec3& v) { return v = v * s; }

        // --- More of each, as other engines have them ---
        Vec2 lerpVec2(const Vec2& o, float t, const Vec2& v) { return v + (o - v) * t; }
        Vec2 towardsVec2(const Vec2& o, float most, const Vec2& v)
        {
            const Vec2 d = o - v;
            const float far = lengthVec2(d);
            return far <= most || far < 1e-8f ? o : v + d * (most / far);
        }
        Vec2 reflectVec2(const Vec2& n, const Vec2& v) { return v - n * (2 * v.dot(n)); }
        Vec2 minVec2(const Vec2& o, const Vec2& v) { return Vec2(fminf(v.x, o.x), fminf(v.y, o.y)); }
        Vec2 maxVec2(const Vec2& o, const Vec2& v) { return Vec2(fmaxf(v.x, o.x), fmaxf(v.y, o.y)); }
        float lengthSquaredVec2(const Vec2& v) { return v.x * v.x + v.y * v.y; }

        float distanceVec3(const Vec3& o, const Vec3& v) { return (v - o).length(); }
        Vec3 lerpVec3(const Vec3& o, float t, const Vec3& v) { return v + (o - v) * t; }
        Vec3 towardsVec3(const Vec3& o, float most, const Vec3& v)
        {
            const Vec3 d = o - v;
            const float far = d.length();
            return far <= most || far < 1e-8f ? o : v + d * (most / far);
        }
        Vec3 reflectVec3(const Vec3& n, const Vec3& v) { return v - n * (2 * v.dot(n)); }
        Vec3 minVec3(const Vec3& o, const Vec3& v) { return Vec3(fminf(v.x, o.x), fminf(v.y, o.y), fminf(v.z, o.z)); }
        Vec3 maxVec3(const Vec3& o, const Vec3& v) { return Vec3(fmaxf(v.x, o.x), fmaxf(v.y, o.y), fmaxf(v.z, o.z)); }
        float lengthSquaredVec3(const Vec3& v) { return v.dot(v); }
        float angleToVec3(const Vec3& o, const Vec3& v)
        {
            const float lengths = v.length() * o.length();
            if (lengths < 1e-12f) return 0;
            const float c = v.dot(o) / lengths;
            return acosf(c < -1 ? -1 : c > 1 ? 1 : c) * 57.2957795f;
        }
        Vec3 rotatedVec3(const Vec3& axis, float degrees, const Vec3& v)
        {
            return axis.length() < 1e-8f ? v : Quat::axisAngle(axis.normalized(), degrees * 0.0174532925f).rotate(v);
        }

        // --- Quat: a rotation in space ---
        void makeQuat(void* memory) { new (memory) Quat(); }
        void makeQuatParts(float x, float y, float z, float w, void* memory) { new (memory) Quat(x, y, z, w); }
        void makeQuatAxis(const Vec3& axis, float degrees, void* memory)
        {
            new (memory) Quat(axis.length() < 1e-8f ? Quat() : Quat::axisAngle(axis.normalized(), degrees * 0.0174532925f));
        }
        void makeQuatAngles(const Vec3& angles, void* memory) { new (memory) Quat(Quat::fromAngles(angles)); }
        Quat timesQuat(const Quat& o, const Quat& q) { return q * o; }
        Vec3 timesVec3(const Vec3& v, const Quat& q) { return q.rotate(v); }
        Quat inverseQuat(const Quat& q) { return q.normalized().conjugate(); }
        Quat normalizedQuat(const Quat& q) { return q.normalized(); }
        Quat slerpQuat(const Quat& o, float t, const Quat& q) { return Quat::slerp(q, o, t); }
        Vec3 anglesQuat(const Quat& q) { return q.angles(); }
        Vec3 forwardQuat(const Quat& q) { return q.rotate(Vec3(0, 0, 1)); }
        Vec3 upQuat(const Quat& q) { return q.rotate(Vec3(0, 1, 0)); }
        Vec3 rightQuat(const Quat& q) { return q.rotate(Vec3(1, 0, 0)); }
        float angleToQuat(const Quat& o, const Quat& q)
        {
            const float d = fabsf(q.x * o.x + q.y * o.y + q.z * o.z + q.w * o.w);
            return 2 * acosf(d > 1 ? 1 : d) * 57.2957795f;
        }
        bool equalsQuat(const Quat& o, const Quat& q) { return q.x == o.x && q.y == o.y && q.z == o.z && q.w == o.w; }
    }

    // Facing along a direction, its top towards up: z goes along forward, as an entity's does.
    Quat lookRotation(const Vec3& forward, const Vec3& up)
    {
        if (forward.length() < 1e-8f)
        {
            return Quat();
        }
        const Vec3 z = forward.normalized();
        Vec3 x = up.cross(z);
        if (x.length() < 1e-6f)
        {
            x = (fabsf(z.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0)).cross(z);
        }
        x = x.normalized();
        const Vec3 y = z.cross(x);
        // From the matrix whose columns are x, y and z.
        const float trace = x.x + y.y + z.z;
        Quat q;
        if (trace > 0)
        {
            const float k = 0.5f / sqrtf(trace + 1);
            q = Quat((y.z - z.y) * k, (z.x - x.z) * k, (x.y - y.x) * k, 0.25f / k);
        }
        else if (x.x > y.y && x.x > z.z)
        {
            const float k = 2 * sqrtf(1 + x.x - y.y - z.z);
            q = Quat(0.25f * k, (y.x + x.y) / k, (z.x + x.z) / k, (y.z - z.y) / k);
        }
        else if (y.y > z.z)
        {
            const float k = 2 * sqrtf(1 + y.y - x.x - z.z);
            q = Quat((y.x + x.y) / k, 0.25f * k, (z.y + y.z) / k, (z.x - x.z) / k);
        }
        else
        {
            const float k = 2 * sqrtf(1 + z.z - x.x - y.y);
            q = Quat((z.x + x.z) / k, (z.y + y.z) / k, 0.25f * k, (x.y - y.x) / k);
        }
        return q.normalized();
    }

    bool bindMath(ScriptHost& host)
    {
        asIScriptEngine* e = host.engine();
        bool ok = true;

        const auto method = [&](const char* type, const char* declaration, const asSFuncPtr& fn, asDWORD convention)
        {
            ok = host.check(e->RegisterObjectMethod(type, declaration, fn, convention), declaration) && ok;
        };
        const auto behaviour = [&](const char* type, asEBehaviours kind, const char* declaration, const asSFuncPtr& fn, asDWORD convention)
        {
            ok = host.check(e->RegisterObjectBehaviour(type, kind, declaration, fn, convention), declaration) && ok;
        };
        const auto property = [&](const char* type, const char* declaration, size_t offset)
        {
            ok = host.check(e->RegisterObjectProperty(type, declaration, static_cast<int>(offset)), declaration) && ok;
        };

        ok = host.check(e->RegisterObjectType("Vec2", sizeof(Vec2), asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS_ALLFLOATS | asGetTypeTraits<Vec2>()), "Vec2") && ok;
        property("Vec2", "float x", offsetof(Vec2, x));
        property("Vec2", "float y", offsetof(Vec2, y));
        behaviour("Vec2", asBEHAVE_CONSTRUCT, "void f()", NX_CONSTRUCTOR(Vec2, ()));
        behaviour("Vec2", asBEHAVE_CONSTRUCT, "void f(float, float)", NX_CONSTRUCTOR(Vec2, (float, float)));
        method("Vec2", "Vec2 opAdd(const Vec2 &in) const", NX_METHOD_PR(Vec2, operator+, (const Vec2&) const, Vec2));
        method("Vec2", "Vec2 opSub(const Vec2 &in) const", NX_METHOD_PR(Vec2, operator-, (const Vec2&) const, Vec2));
        method("Vec2", "Vec2 opMul(float) const", NX_METHOD_PR(Vec2, operator*, (float) const, Vec2));
        method("Vec2", "Vec2 opMul_r(float) const", NX_OBJ_LAST(scaleVec2));
        method("Vec2", "Vec2 opDiv(float) const", NX_METHOD_PR(Vec2, operator/, (float) const, Vec2));
        method("Vec2", "Vec2& opAddAssign(const Vec2 &in)", NX_OBJ_LAST(addVec2));
        method("Vec2", "Vec2& opSubAssign(const Vec2 &in)", NX_OBJ_LAST(subtractVec2));
        method("Vec2", "Vec2& opMulAssign(float)", NX_OBJ_LAST(multiplyVec2));
        method("Vec2", "Vec2 opNeg() const", NX_METHOD_PR(Vec2, operator-, () const, Vec2));
        method("Vec2", "bool opEquals(const Vec2 &in) const", NX_METHOD_PR(Vec2, operator==, (const Vec2&) const, bool));
        method("Vec2", "float dot(const Vec2 &in) const", NX_METHOD(Vec2, dot));
        method("Vec2", "float length() const", NX_OBJ_LAST(lengthVec2));
        method("Vec2", "Vec2 normalized() const", NX_OBJ_LAST(normalizedVec2));
        method("Vec2", "float cross(const Vec2 &in) const", NX_OBJ_LAST(crossVec2));
        method("Vec2", "float distance(const Vec2 &in) const", NX_OBJ_LAST(distanceVec2));
        method("Vec2", "float angle() const", NX_OBJ_LAST(angleVec2));
        method("Vec2", "Vec2 rotated(float degrees) const", NX_OBJ_LAST(rotatedVec2));
        method("Vec2", "Vec2 perpendicular() const", NX_OBJ_LAST(perpendicularVec2));
        method("Vec2", "Vec2 lerp(const Vec2 &in, float) const", NX_OBJ_LAST(lerpVec2));
        method("Vec2", "Vec2 moveTowards(const Vec2 &in, float) const", NX_OBJ_LAST(towardsVec2));
        method("Vec2", "Vec2 reflect(const Vec2 &in) const", NX_OBJ_LAST(reflectVec2));
        method("Vec2", "Vec2 min(const Vec2 &in) const", NX_OBJ_LAST(minVec2));
        method("Vec2", "Vec2 max(const Vec2 &in) const", NX_OBJ_LAST(maxVec2));
        method("Vec2", "float lengthSquared() const", NX_OBJ_LAST(lengthSquaredVec2));

        ok = host.check(e->RegisterObjectType("Vec3", sizeof(Vec3), asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS_ALLFLOATS | asGetTypeTraits<Vec3>()), "Vec3") && ok;
        property("Vec3", "float x", offsetof(Vec3, x));
        property("Vec3", "float y", offsetof(Vec3, y));
        property("Vec3", "float z", offsetof(Vec3, z));
        behaviour("Vec3", asBEHAVE_CONSTRUCT, "void f()", NX_CONSTRUCTOR(Vec3, ()));
        behaviour("Vec3", asBEHAVE_CONSTRUCT, "void f(float, float, float)", NX_CONSTRUCTOR(Vec3, (float, float, float)));
        method("Vec3", "Vec3 opAdd(const Vec3 &in) const", NX_METHOD_PR(Vec3, operator+, (const Vec3&) const, Vec3));
        method("Vec3", "Vec3 opSub(const Vec3 &in) const", NX_METHOD_PR(Vec3, operator-, (const Vec3&) const, Vec3));
        method("Vec3", "Vec3 opMul(float) const", NX_METHOD_PR(Vec3, operator*, (float) const, Vec3));
        method("Vec3", "Vec3 opMul_r(float) const", NX_OBJ_LAST(scaleVec3));
        method("Vec3", "Vec3 opDiv(float) const", NX_METHOD_PR(Vec3, operator/, (float) const, Vec3));
        method("Vec3", "Vec3& opAddAssign(const Vec3 &in)", NX_OBJ_LAST(addVec3));
        method("Vec3", "Vec3& opSubAssign(const Vec3 &in)", NX_OBJ_LAST(subtractVec3));
        method("Vec3", "Vec3& opMulAssign(float)", NX_OBJ_LAST(multiplyVec3));
        method("Vec3", "Vec3 opNeg() const", NX_METHOD_PR(Vec3, operator-, () const, Vec3));
        method("Vec3", "bool opEquals(const Vec3 &in) const", NX_METHOD_PR(Vec3, operator==, (const Vec3&) const, bool));
        method("Vec3", "float dot(const Vec3 &in) const", NX_METHOD(Vec3, dot));
        method("Vec3", "Vec3 cross(const Vec3 &in) const", NX_METHOD(Vec3, cross));
        method("Vec3", "float length() const", NX_METHOD(Vec3, length));
        method("Vec3", "Vec3 normalized() const", NX_METHOD(Vec3, normalized));
        method("Vec3", "float distance(const Vec3 &in) const", NX_OBJ_LAST(distanceVec3));
        method("Vec3", "Vec3 lerp(const Vec3 &in, float) const", NX_OBJ_LAST(lerpVec3));
        method("Vec3", "Vec3 moveTowards(const Vec3 &in, float) const", NX_OBJ_LAST(towardsVec3));
        method("Vec3", "Vec3 reflect(const Vec3 &in) const", NX_OBJ_LAST(reflectVec3));
        method("Vec3", "Vec3 min(const Vec3 &in) const", NX_OBJ_LAST(minVec3));
        method("Vec3", "Vec3 max(const Vec3 &in) const", NX_OBJ_LAST(maxVec3));
        method("Vec3", "float lengthSquared() const", NX_OBJ_LAST(lengthSquaredVec3));
        method("Vec3", "float angleTo(const Vec3 &in) const", NX_OBJ_LAST(angleToVec3));
        method("Vec3", "Vec3 rotated(const Vec3 &in, float) const", NX_OBJ_LAST(rotatedVec3));

        ok = host.check(e->RegisterObjectType("Quat", sizeof(Quat), asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS_ALLFLOATS | asGetTypeTraits<Quat>()), "Quat") && ok;
        property("Quat", "float x", offsetof(Quat, x));
        property("Quat", "float y", offsetof(Quat, y));
        property("Quat", "float z", offsetof(Quat, z));
        property("Quat", "float w", offsetof(Quat, w));
        behaviour("Quat", asBEHAVE_CONSTRUCT, "void f()", NX_OBJ_LAST(makeQuat));
        behaviour("Quat", asBEHAVE_CONSTRUCT, "void f(float, float, float, float)", NX_OBJ_LAST(makeQuatParts));
        behaviour("Quat", asBEHAVE_CONSTRUCT, "void f(const Vec3 &in, float)", NX_OBJ_LAST(makeQuatAxis));
        behaviour("Quat", asBEHAVE_CONSTRUCT, "void f(const Vec3 &in)", NX_OBJ_LAST(makeQuatAngles));
        method("Quat", "Quat opMul(const Quat &in) const", NX_OBJ_LAST(timesQuat));
        method("Quat", "Vec3 opMul(const Vec3 &in) const", NX_OBJ_LAST(timesVec3));
        method("Quat", "bool opEquals(const Quat &in) const", NX_OBJ_LAST(equalsQuat));
        method("Quat", "Quat inverse() const", NX_OBJ_LAST(inverseQuat));
        method("Quat", "Quat normalized() const", NX_OBJ_LAST(normalizedQuat));
        method("Quat", "Quat slerp(const Quat &in, float) const", NX_OBJ_LAST(slerpQuat));
        method("Quat", "Vec3 angles() const", NX_OBJ_LAST(anglesQuat));
        method("Quat", "Vec3 forward() const", NX_OBJ_LAST(forwardQuat));
        method("Quat", "Vec3 up() const", NX_OBJ_LAST(upQuat));
        method("Quat", "Vec3 right() const", NX_OBJ_LAST(rightQuat));
        method("Quat", "float angleTo(const Quat &in) const", NX_OBJ_LAST(angleToQuat));
        return ok;
    }
}
