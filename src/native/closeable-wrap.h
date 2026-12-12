#ifndef _MEDIA_DECODERS_CLOSEABLE_WRAP_H_
#define _MEDIA_DECODERS_CLOSEABLE_WRAP_H_

#include <napi.h>
#include "env-registry.h"

template <typename T>
class CloseableWrap : public Napi::ObjectWrap<T> {
public:
	static void closeAll (Napi::Env env)
	{
		for (CloseableWrap *item : _registry.take(env)) { static_cast<T *>(item)->_close(); }
	}

protected:
	CloseableWrap (const Napi::CallbackInfo &info)
		: Napi::ObjectWrap<T>(info)
		, _env(info.Env())
	{
		_registry.add(_env, this);
	}

	~CloseableWrap ()
	{
		_registry.remove(_env, this);
	}

	Napi::Env _env;

private:
	static inline EnvRegistry<CloseableWrap> _registry;
};

#endif // _MEDIA_DECODERS_CLOSEABLE_WRAP_H_
