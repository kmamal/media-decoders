#ifndef _MEDIA_DECODERS_ENV_REGISTRY_H_
#define _MEDIA_DECODERS_ENV_REGISTRY_H_

#include <node_api.h>
#include <map>
#include <set>
#include <mutex>

template <typename T>
class EnvRegistry {
public:
	void add (napi_env env, T *item)
	{
		std::unique_lock<std::mutex> lock(_mutex);
		_items[env].insert(item);
	}

	void remove (napi_env env, T *item)
	{
		std::unique_lock<std::mutex> lock(_mutex);
		auto it = _items.find(env);
		if (it != _items.end()) { it->second.erase(item); }
	}

	std::set<T *> take (napi_env env)
	{
		std::unique_lock<std::mutex> lock(_mutex);
		auto it = _items.find(env);
		if (it == _items.end()) { return {}; }
		std::set<T *> items = std::move(it->second);
		_items.erase(it);
		return items;
	}

private:
	std::mutex _mutex;
	std::map<napi_env, std::set<T *>> _items;
};

#endif // _MEDIA_DECODERS_ENV_REGISTRY_H_
