#ifndef _MEDIA_DECODERS_FEED_READER_BASE_H_
#define _MEDIA_DECODERS_FEED_READER_BASE_H_

#include <napi.h>
#include "feed-binding.h"
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include "env-registry.h"
#include <vector>

template <typename T, typename Core>
class FeedReaderBase : public Napi::ObjectWrap<T> {
public:
	static void closeAll (Napi::Env env)
	{
		for (T *reader : _registry.take(env)) { reader->_close(); }
	}

protected:
	using Wrap = Napi::ObjectWrap<T>;
	using Callback = Napi::Value (T::*)(const Napi::CallbackInfo &);

	FeedReaderBase (const Napi::CallbackInfo &info)
		: Wrap(info)
		, _env(info.Env())
	{}

	~FeedReaderBase ()
	{
		_registry.remove(_env, static_cast<T *>(this));
	}

	static Napi::Function _define (Napi::Env env, const char *name, std::vector<typename Wrap::PropertyDescriptor> properties)
	{
		properties.push_back(Wrap::InstanceMethod("wait", static_cast<Callback>(&FeedReaderBase::wait)));
		properties.push_back(Wrap::InstanceMethod("close", static_cast<Callback>(&FeedReaderBase::close)));
		properties.push_back(Wrap::InstanceAccessor("seeking", static_cast<Callback>(&FeedReaderBase::getSeeking), nullptr));
		properties.push_back(Wrap::InstanceAccessor("error", static_cast<Callback>(&FeedReaderBase::getError), nullptr));
		return Wrap::DefineClass(env, name, properties);
	}

	std::shared_ptr<typename Core::State> _parse (const Napi::Value &value, const char *message)
	{
		FeedRef feed = feedFromValue(value);
		if (!feed) { return nullptr; }
		std::shared_ptr<typename Core::State> header = feedAs<typename Core::State>(feed);
		if (!header) { Napi::TypeError::New(value.Env(), message).ThrowAsJavaScriptException(); }
		return header;
	}

	bool _claim (Napi::Env env, std::shared_ptr<typename Core::State> feed)
	{
		if (_core.claim(std::move(feed))) { return true; }
		const char *message = Core::State::MAX_READERS == 1 ? "the feed already has a reader" : "the feed already has the maximum number of readers";
		Napi::Error error = Napi::Error::New(env, message);
		error.Set("code", Napi::String::New(env, "ERR_FEED_BUSY"));
		error.ThrowAsJavaScriptException();
		return false;
	}

	std::function<void ()> _start (Napi::Env env, const Napi::Value &callback, const char *name)
	{
		_tsfn = Napi::ThreadSafeFunction::New(env, callback.As<Napi::Function>(), name, 0, 1);
		_tsfn.Unref(env);
		_started = true;
		_registry.add(env, static_cast<T *>(this));
		_waker = std::make_shared<Waker>();
		_waker->tsfn = _tsfn;
		return [waker = _waker] () {
			std::unique_lock<std::mutex> lock(waker->mutex);
			if (waker->alive) { waker->tsfn.NonBlockingCall(); }
		};
	}

	void _close ()
	{
		if (!_started) { return; }
		_started = false;
		_core.close();
		static_cast<T *>(this)->_release();
		{
			std::unique_lock<std::mutex> lock(_waker->mutex);
			_waker->alive = false;
		}
		_waker.reset();
		_tsfn.Release();
	}

	Napi::Value wait (const Napi::CallbackInfo &info)
	{
		Napi::Env env = info.Env();
		const bool waiting = info[0].ToBoolean();
		if (!_core.open()) { return env.Undefined(); }
		_core.setWaiting(waiting);
		if (waiting != _waiting) {
			_waiting = waiting;
			if (waiting) { _tsfn.Ref(env); }
			else { _tsfn.Unref(env); }
		}
		return env.Undefined();
	}

	Napi::Value close (const Napi::CallbackInfo &info)
	{
		_close();
		return info.Env().Undefined();
	}

	Napi::Value getSeeking (const Napi::CallbackInfo &info)
	{
		return Napi::Boolean::New(info.Env(), _core.seeking());
	}

	Napi::Value getError (const Napi::CallbackInfo &info)
	{
		Napi::Env env = info.Env();
		std::string message;
		const int code = _core.error(&message);
		if (code == 0) { return env.Null(); }
		Napi::Object result = Napi::Object::New(env);
		result.Set("code", Napi::Number::New(env, code));
		result.Set("message", Napi::String::New(env, message));
		return result;
	}

	// Shared with the feed's wake callback, so a wake that arrives after close is harmless.
	struct Waker {
		std::mutex mutex;
		Napi::ThreadSafeFunction tsfn;
		bool alive = true;
	};

	Napi::Env _env;
	Core _core;
	Napi::ThreadSafeFunction _tsfn;
	std::shared_ptr<Waker> _waker;
	bool _started = false;
	bool _waiting = false;

private:
	static inline EnvRegistry<T> _registry;
};

#endif // _MEDIA_DECODERS_FEED_READER_BASE_H_
