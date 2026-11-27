#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <unordered_map>
#include <vector>
#include <cmath>
#include <algorithm>

using namespace geode::prelude;

static bool g_injecting = false;
static constexpr float BUCKET = 60.f;
static constexpr float STEP = 8.f;

// s: 0 = целый блок, иначе угол с прямым углом треугольника:
// 1 = лево-низ, 2 = право-низ, 3 = лево-верх, 4 = право-верх
struct Box { float x0, y0, x1, y1; int s; };

class $modify(WaveAssist, GJBaseGameLayer) {
	struct Fields {
		std::unordered_map<int, std::vector<Box>> buckets;
		size_t cachedCount = 0;
		bool active = false;
		bool down = false;
		int budget = 0;
	};

	void handleButton(bool down, int button, bool isPlayer1) {
		// пока работает помощник, палец глушим
		if (m_fields->active && !g_injecting && button == 1) return;
		GJBaseGameLayer::handleButton(down, button, isPlayer1);
	}

	void rebuildCache() {
		auto f = m_fields.self();
		f->buckets.clear();
		if (!m_objects) return;
		for (auto obj : CCArrayExt<GameObject*>(m_objects)) {
			if (!obj) continue;
			auto t = obj->m_objectType;
			if (t != GameObjectType::Solid
				&& t != GameObjectType::Hazard
				&& t != GameObjectType::Slope) continue;

			auto r = obj->getObjectRect();
			Box b{r.getMinX(), r.getMinY(), r.getMaxX(), r.getMaxY(), 0};

			if (t == GameObjectType::Slope) {
				int rot = ((int)std::lround(obj->getRotation() / 90.f) % 4 + 4) % 4;
				bool fx = obj->m_isFlipX;
				bool fy = obj->m_isFlipY;
				// по умолчанию скос ◢ (прямой угол справа-снизу)
				// порядок по часовой: 0 = право-низ, 1 = лево-низ, 2 = лево-верх, 3 = право-верх
				int idx = !fy ? (fx ? 1 : 0) : (fx ? 2 : 3);
				int k = (idx + rot) % 4;
				static const int codes[4] = {2, 1, 3, 4};
				b.s = codes[k];
			}

			int i0 = (int)std::floor(b.x0 / BUCKET);
			int i1 = (int)std::floor(b.x1 / BUCKET);
			for (int i = i0; i <= i1; i++) f->buckets[i].push_back(b);
		}
		f->cachedCount = m_objects->count();
	}

	bool hits(float x, float y, float h) {
		auto f = m_fields.self();
		int i0 = (int)std::floor((x - h) / BUCKET);
		int i1 = (int)std::floor((x + h) / BUCKET);
		for (int i = i0; i <= i1; i++) {
			auto it = f->buckets.find(i);
			if (it == f->buckets.end()) continue;
			for (auto& b : it->second) {
				float ox0 = std::max(x - h, b.x0), ox1 = std::min(x + h, b.x1);
				float oy0 = std::max(y - h, b.y0), oy1 = std::min(y + h, b.y1);
				if (ox0 >= ox1 || oy0 >= oy1) continue;
				if (b.s == 0) return true;

				float w = b.x1 - b.x0;
				float hh = b.y1 - b.y0;
				if (w <= 0.f || hh <= 0.f) return true;

				// расстояние от прямого угла до ближайшей точки пересечения
				float u = (b.s == 1 || b.s == 3) ? (ox0 - b.x0) : (b.x1 - ox1);
				float v = (b.s == 1 || b.s == 2) ? (oy0 - b.y0) : (b.y1 - oy1);
				if (u / w + v / hh < 1.f) return true;
			}
		}
		return false;
	}

	bool path(float x, float y, int last, int depth, float slope, float h) {
		if (depth <= 0) return true;
		auto f = m_fields.self();
		if (--f->budget < 0) return true; // бюджет вышел, считаем безопасным
		for (int k = 0; k < 2; k++) {
			int d = (k == 0) ? last : -last;
			float nx = x + STEP;
			float ny = y + d * slope * STEP;
			if (hits(nx, ny, h)) continue;
			if (path(nx, ny, d, depth - 1, slope, h)) return true;
		}
		return false;
	}

	int chooseDir(float x, float y, int cur, int depth, float slope, float h) {
		auto f = m_fields.self();
		for (int k = 0; k < 2; k++) {
			int d = (k == 0) ? cur : -cur;
			float nx = x + STEP;
			float ny = y + d * slope * STEP;
			if (hits(nx, ny, h)) continue;
			f->budget = 4000;
			if (path(nx, ny, d, depth - 1, slope, h)) return d;
		}
		return cur; // выхода нет, ничего не меняем
	}

	void setHold(bool hold) {
		auto f = m_fields.self();
		if (hold == f->down) return;
		g_injecting = true;
		if (hold) this->handleButton(true, 1, true);
		else      this->handleButton(false, 1, true);
		g_injecting = false;
		f->down = hold;
	}

	void update(float dt) {
		auto f = m_fields.self();
		auto mod = Mod::get();
		auto p = m_player1;

		bool on = mod->getSettingValue<bool>("enabled")
			&& PlayLayer::get() && p && p->m_isDart && !p->m_isDead;

		if (!on) {
			if (f->active) {
				f->active = false;
				g_injecting = true;
				this->handleButton(false, 1, true);
				g_injecting = false;
				f->down = false;
			}
			GJBaseGameLayer::update(dt);
			return;
		}

		if (!f->active) {
			f->active = true;
			g_injecting = true;
			this->handleButton(false, 1, true);
			g_injecting = false;
			f->down = false;
		}

		if (!m_objects || f->cachedCount != m_objects->count()) rebuildCache();

		float slope = p->m_vehicleSize < 1.f ? 2.f : 1.f;
		float margin = static_cast<float>(mod->getSettingValue<double>("margin"));
		float h = 5.f * p->m_vehicleSize + margin;
		int depth = std::max(
			1, static_cast<int>(mod->getSettingValue<int64_t>("lookahead") / STEP)
		);

		int cur = f->down ? 1 : -1;
		if (p->m_isUpsideDown) cur = -cur;

		int d = chooseDir(p->getPositionX(), p->getPositionY(), cur, depth, slope, h);
		bool hold = p->m_isUpsideDown ? (d == -1) : (d == 1);
		setHold(hold);

		GJBaseGameLayer::update(dt);
	}
};
