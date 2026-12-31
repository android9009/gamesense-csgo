#pragma once
#include "skeet/lagcomp/history.hpp"
#include <cstdint>

namespace skeet::resolver_runtime {
// fix99: дрожание взгляда и тела + подсказки стороны тела для резолвера.
//
// Источники: Plyxen/nori ResolverLogic.h (follow()/sideFromLowerBody(),
// FollowsView, exactUpdate), seltonmt012/Sel01-Solver (jitter-классификация),
// skeet/gamesense resolver.cpp (detect_side, check_low_delta_desync).
//
// Дрожание - это чередующиеся скачки yaw на >=12 градусов. Два вида:
//  * взгляд (player_history_1ac) чередуется - yaw jitter, тело следует за
//    взглядом с другой стороны;
//  * тело (animation_yaw) чередуется между -58 и +58 - jitter body yaw, сторона
//    тела читается прямо из animation_yaw.
// Для такой цели поза существует только в точной записи апдейта: сервер
// смешивает углы между апдейтами, поэтому интерполяция и экстраполяция по ней
// запрещены, а сторона тела берётся из дрожания.
inline constexpr float view_jitter_jump_degrees = 12.0f;
inline constexpr std::uint32_t view_jitter_quiet_ticks = 8;
inline constexpr std::uint32_t view_jitter_default_ages = 8;
// Мёртвая зона, ниже которой разница animation_yaw и yaw взгляда не считается
// стороной тела (обычный доворот анимации, а не десинк).
inline constexpr float body_side_deadzone_degrees = 10.0f;

struct ViewJitter {
    bool jittering = false; // взгляд чередуется (yaw jitter)
    std::int8_t side = 0;   // направление последнего скачка взгляда: +1 влево, -1 вправо
    bool body_jitters = false; // тело чередуется между сторонами (jitter body yaw)
    std::int8_t body_side = 0; // сторона тела в новейшей записи: +1 влево, -1 вправо, 0 центр
    float amplitude = 0.0f; // средний |скачок| взгляда по найденным скачкам, градусы
    std::uint32_t jumps = 0;
    // Позу можно брать только из точной записи апдейта.
    bool exact_only() const noexcept { return jittering || body_jitters; }
};

// По кольцу записей находит чередующиеся скачки >= view_jitter_jump_degrees,
// идя от старых записей к новым, отдельно по yaw взгляда (player_history_1ac)
// и по yaw тела (animation_yaw). Останавливается на разрыве: flags 0x200,
// неподвижный/убывающий simulation_tick, origin дальше 64u. Считает только
// записи в пределах ages.
ViewJitter detect_view_jitter(const lagcomp::RecordRing& ring,
                              std::uint32_t ages = view_jitter_default_ages) noexcept;

// Сторона тела, следующая за дрожанием взгляда: взгляд влево -> тело вправо.
// Возвращает попытку резолвера: 1 = тело вправо (-max), 2 = тело влево (+max),
// 0 = центр (нет сигнала).
std::uint8_t jitter_body_attempt(std::int8_t view_side) noexcept;

// Сторона тела прямо из animation_yaw: при jitter body yaw она и есть ответ.
// 1 = тело вправо (-max), 2 = тело влево (+max), 0 = центр/мёртвая зона.
std::uint8_t body_attempt_from_animation(float animation_yaw, float eye_yaw) noexcept;

// Пока цель стоит и смотрит в пол или в небо, её LBY отвернут от настоящей
// стороны, чтобы сбить резолвер (nori sideFromLowerBody). Возвращает сторону
// тела относительно взгляда: +1 влево, -1 вправо, 0 без сигнала.
int lower_body_side(float eye_pitch, float lower_body_yaw, float eye_yaw, float speed) noexcept;
// Сторона тела -> попытка резолвера (1 = вправо/-max, 2 = влево/+max, 0 = центр).
std::uint8_t lower_body_attempt(int side) noexcept;
} // namespace skeet::resolver_runtime